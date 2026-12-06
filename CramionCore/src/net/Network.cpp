// Multijugador sobre ENet (ver Network.h).

#include "CramionCore/net/Network.h"

#include "CramionCore/cvar/CVar.h"

#include <enet/enet.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <random>
#include <mutex>
#include <set>
#include <unordered_map>

namespace cramion::net {

namespace {

// ENet se inicia una vez aunque haya varias sesiones (pruebas, editor).
std::mutex g_enet_mutex;
int g_enet_users = 0;

bool acquireEnet() {
    std::lock_guard lock(g_enet_mutex);
    if (g_enet_users == 0 && enet_initialize() != 0) return false;
    ++g_enet_users;
    return true;
}

void releaseEnet() {
    std::lock_guard lock(g_enet_mutex);
    if (g_enet_users > 0 && --g_enet_users == 0) enet_deinitialize();
}

// Tipos de paquete.
enum Msg : std::uint8_t {
    kWelcome = 1,    // servidor -> nuevo: tu id y los jugadores
    kJoin = 2,       // servidor -> todos: entra un jugador
    kLeave = 3,      // servidor -> todos: sale un jugador
    kUser = 4,       // mensaje de un script (from, target, nombre, valor)
    kSpawn = 5,      // objeto nuevo
    kDespawn = 6,    // objeto borrado
    kTransform = 7,  // posicion y giro
    kVar = 8,        // variable de red
    kScene = 9,      // cargar escena
    kCorrect = 10,   // servidor -> dueno: vuelve a esta posicion
    kVoice = 11,     // voz: quien habla + 20 ms en mu-law
    // 3.0 (solo a quien los entiende: capacidades o protocolo 3).
    kRpc = 12,          // flags, from, net_id, destino, cliente, nombre, argumentos
    kUserEx = 13,       // mensaje con modo: modo, from, target, secuencia, nombre, valor
    kHello = 14,        // cliente -> servidor: lo que sabe hacer (tras un Welcome con capacidades)
    kSnapshot = 15,     // servidor -> cliente (protocolo 3): instantanea con deltas
    kSnapshotAck = 16,  // cliente -> servidor (protocolo 3): ultima instantanea + mascara + reenvios enteros
};

constexpr std::uint8_t kChannelReliable = 0;
constexpr std::uint8_t kChannelFast = 1;
constexpr std::uint8_t kChannelSnapshot = 2;  // protocolo 3: las instantaneas (no se mezclan con la voz)
constexpr std::size_t kChannelsClassic = 2;   // protocolo 2: los de siempre (lo que espera un servidor viejo)
constexpr std::size_t kChannelsDelta = 3;
constexpr int kMaxDepth = 16;
// kRpc: bit 0 de los flags = fiable.
constexpr std::uint8_t kRpcReliable = 1;
// Protocolo 3: instantaneas de como mucho esto (sin trocear en ENet) y como
// mucho estas por conexion en cada envio; bases de hasta esta edad.
constexpr std::size_t kSnapshotMaxBytes = 1100;
constexpr int kSnapshotMaxPackets = 8;
constexpr std::uint32_t kMaxBaseAge = 255;
constexpr std::size_t kSnapshotRing = 24;  // estados recibidos que guarda el cliente por objeto
// Dato de desconexion del servidor a un cliente de otra version: "PR" en los
// 16 bits altos y la version del servidor en los bajos.
constexpr std::uint32_t kRejectProtocol = 0x50520000u;

// --- Escritura y lectura binaria (little endian, como x64) ---
void put8(std::string& out, std::uint8_t v) { out.push_back(static_cast<char>(v)); }
void put16(std::string& out, std::uint16_t v) {
    char b[2];
    std::memcpy(b, &v, 2);
    out.append(b, 2);
}
void put32(std::string& out, std::uint32_t v) {
    char b[4];
    std::memcpy(b, &v, 4);
    out.append(b, 4);
}
void putF(std::string& out, float v) {
    char b[4];
    std::memcpy(b, &v, 4);
    out.append(b, 4);
}
void putD(std::string& out, double v) {
    char b[8];
    std::memcpy(b, &v, 8);
    out.append(b, 8);
}
void putStr(std::string& out, const std::string& s) {
    put32(out, static_cast<std::uint32_t>(s.size()));
    out += s;
}
void putVec3(std::string& out, const core::Vec3& v) {
    putF(out, v.x);
    putF(out, v.y);
    putF(out, v.z);
}
void putQuat(std::string& out, const core::Quat& q) {
    putF(out, q.x);
    putF(out, q.y);
    putF(out, q.z);
    putF(out, q.w);
}

// Giro comprimido (smallest three): el componente mayor se reconstruye; los
// otros tres van en 10 bits cada uno (+-1/sqrt(2)) y 2 bits dicen cual falta.
void putQuatPacked(std::string& out, core::Quat q) {
    const float c[4] = {q.x, q.y, q.z, q.w};
    int largest = 0;
    for (int i = 1; i < 4; ++i) {
        if (std::abs(c[i]) > std::abs(c[largest])) largest = i;
    }
    const float sign = c[largest] < 0.0f ? -1.0f : 1.0f;
    std::uint32_t packed = static_cast<std::uint32_t>(largest) << 30;
    int shift = 20;
    for (int i = 0; i < 4; ++i) {
        if (i == largest) continue;
        const float v = std::clamp(c[i] * sign * 1.41421356f, -1.0f, 1.0f);  // -1..1
        const auto bits = static_cast<std::uint32_t>(std::lround((v * 0.5f + 0.5f) * 1023.0f));
        packed |= (bits & 1023u) << shift;
        shift -= 10;
    }
    put32(out, packed);
}

core::Quat unpackQuat(std::uint32_t packed) {
    const int largest = static_cast<int>(packed >> 30);
    float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float sum = 0.0f;
    int shift = 20;
    for (int i = 0; i < 4; ++i) {
        if (i == largest) continue;
        const float v = (static_cast<float>((packed >> shift) & 1023u) / 1023.0f * 2.0f - 1.0f) / 1.41421356f;
        c[i] = v;
        sum += v * v;
        shift -= 10;
    }
    c[largest] = std::sqrt(std::max(1.0f - sum, 0.0f));
    core::Quat q;
    q.x = c[0];
    q.y = c[1];
    q.z = c[2];
    q.w = c[3];
    return core::normalize(q);
}

cvar::CVar<int> g_sim_latency("net.SimLatencyMs", 0, "Simulador de red: retraso anadido a cada paquete (ms)", cvar::None, 0, 5000);
cvar::CVar<int> g_sim_jitter("net.SimJitterMs", 0, "Simulador de red: variacion aleatoria del retraso (ms)", cvar::None, 0, 2000);
cvar::CVar<int> g_sim_loss("net.SimLossPercent", 0, "Simulador de red: paquetes no fiables que se pierden (%)", cvar::None, 0, 100);

// 3.0: ajustes de las partidas que se abran (NetSettings::fromCVars), en
// ProjectSettings/CVars.json: el juego, el editor y CramionServer leen los
// mismos. net.Replication 0 = la de siempre (protocolo 2).
cvar::CVar<int> g_replication("net.Replication", 0,
                              "Replicacion de los objetos de red: 0 la de siempre (protocolo 2), 1 por deltas con "
                              "presupuesto y prioridad (protocolo 3; cliente y servidor deben coincidir)",
                              cvar::Saved, 0, 1);
cvar::CVar<float> g_position_precision("net.PositionPrecision", 0.001f,
                                       "Protocolo 3: precision de las posiciones replicadas (m por paso)", cvar::Saved,
                                       0.0001f, 1.0f);
cvar::CVar<int> g_rotation_bits("net.RotationBits", 10, "Protocolo 3: bits por componente del giro (smallest three)",
                                cvar::Saved, 6, 15);
cvar::CVar<float> g_snapshot_rate("net.SnapshotRate", 20.0f, "Protocolo 3: instantaneas por segundo del servidor",
                                  cvar::Saved, 1.0f, 120.0f);
cvar::CVar<int> g_bandwidth("net.BandwidthBudget", 64000,
                            "Protocolo 3: bytes por segundo de instantaneas por conexion (0 = sin limite)", cvar::Saved, 0,
                            10000000);
cvar::CVar<float> g_interest_radius("net.InterestRadius", 0.0f,
                                    "Protocolo 3: radio de interes (m); mas lejos del jugador no se manda (0 = todo)",
                                    cvar::Saved, 0.0f, 1000000.0f);
cvar::CVar<float> g_priority_distance("net.PriorityDistance", 25.0f,
                                      "Protocolo 3: a esta distancia del jugador un objeto tiene la mitad de prioridad (m)",
                                      cvar::Saved, 0.1f, 100000.0f);
cvar::CVar<int> g_rpc_rate("net.RpcRateLimit", 60, "RPC por segundo que acepta el servidor de cada conexion (0 = sin limite)",
                           cvar::Saved, 0, 100000);
cvar::CVar<int> g_rpc_max_bytes("net.RpcMaxBytes", 8192, "Tamano maximo de un RPC (nombre y argumentos, bytes)", cvar::Saved,
                                64, 1 << 20);

double sessionClock() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

constexpr double kHistorySeconds = 1.5;

struct Reader {
    const std::string& data;
    std::size_t at = 0;
    bool ok = true;

    bool need(std::size_t n) {
        if (!ok || at + n > data.size()) ok = false;
        return ok;
    }
    std::uint8_t u8() {
        if (!need(1)) return 0;
        return static_cast<std::uint8_t>(data[at++]);
    }
    std::uint16_t u16() {
        std::uint16_t v = 0;
        if (need(2)) {
            std::memcpy(&v, data.data() + at, 2);
            at += 2;
        }
        return v;
    }
    std::uint32_t u32() {
        std::uint32_t v = 0;
        if (need(4)) {
            std::memcpy(&v, data.data() + at, 4);
            at += 4;
        }
        return v;
    }
    float f32() {
        float v = 0.0f;
        if (need(4)) {
            std::memcpy(&v, data.data() + at, 4);
            at += 4;
        }
        return v;
    }
    double f64() {
        double v = 0.0;
        if (need(8)) {
            std::memcpy(&v, data.data() + at, 8);
            at += 8;
        }
        return v;
    }
    std::string str() {
        const std::uint32_t n = u32();
        if (!need(n)) return {};
        std::string s = data.substr(at, n);
        at += n;
        return s;
    }
    core::Vec3 vec3() {
        core::Vec3 v;
        v.x = f32();
        v.y = f32();
        v.z = f32();
        return v;
    }
    core::Quat quat() {
        core::Quat q;
        q.x = f32();
        q.y = f32();
        q.z = f32();
        q.w = f32();
        return q;
    }
    // Posicion absoluta: sector (3 x int16) + resto (3 x float).
    NetPosition pos() {
        const auto sx = static_cast<std::int16_t>(u16());
        const auto sy = static_cast<std::int16_t>(u16());
        const auto sz = static_cast<std::int16_t>(u16());
        const double rx = f32();
        const double ry = f32();
        const double rz = f32();
        return NetPosition{sx * kSectorSize + rx, sy * kSectorSize + ry, sz * kSectorSize + rz};
    }
};

// Sector de 1024 m de una coordenada y lo que queda dentro (0..1024).
void sectorOf(double v, std::int16_t& sector, float& rest) {
    double s = std::floor(v / kSectorSize);
    if (!std::isfinite(s)) s = 0.0;
    s = std::clamp(s, -32768.0, 32767.0);  // +-33.000 km; mas alla, el resto crece (y pierde precision)
    sector = static_cast<std::int16_t>(s);
    rest = static_cast<float>(v - s * kSectorSize);
}

// Windows: un UDP a un puerto cerrado (o a un cliente que se cayo) devuelve un
// ICMP que Winsock convierte en error del socket (WSAECONNRESET); ENet corta
// entonces cada vuelta antes de contar los tiempos de espera y la conexion no
// caduca nunca. Se desactiva ese aviso en el socket.
void ignoreConnectionReset(ENetHost* host) {
#ifdef _WIN32
    constexpr DWORD kSioUdpConnReset = 0x9800000C;  // SIO_UDP_CONNRESET
    BOOL report = FALSE;
    DWORD bytes = 0;
    WSAIoctl(static_cast<SOCKET>(host->socket), kSioUdpConnReset, &report, sizeof(report), nullptr, 0, &bytes, nullptr, nullptr);
#else
    (void)host;
#endif
}

std::uint32_t peerId(const ENetPeer* peer) {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(peer->data));
}

// --- 3.0 ---

// Bytes del giro empaquetado con `bits` por componente (2 + 3 x bits).
std::size_t rotationBytes(int bits) { return (2u + 3u * static_cast<std::size_t>(std::clamp(bits, 6, 15)) + 7u) / 8u; }

void putRotation(std::string& out, std::uint64_t packed, int bits) {
    const std::size_t n = rotationBytes(bits);
    for (std::size_t i = 0; i < n; ++i) out.push_back(static_cast<char>((packed >> (8u * i)) & 0xFFu));
}

bool getRotation(const std::string& in, std::size_t& at, int bits, std::uint64_t& packed) {
    const std::size_t n = rotationBytes(bits);
    if (at + n > in.size()) return false;
    packed = 0;
    for (std::size_t i = 0; i < n; ++i) packed |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[at + i])) << (8u * i);
    at += n;
    return true;
}

// Paquete del nuevo tipo con su forma de envio, guardado hasta saber si el
// otro lo entiende (y lo que se manda si no).
struct WaitingPacket {
    std::string data;
    std::uint8_t channel = kChannelReliable;
    std::uint32_t flags = ENET_PACKET_FLAG_RELIABLE;
    std::string fallback;
    bool fallback_reliable = false;
    std::uint32_t feature = 0;  // lo que tiene que entender (su Hello lo dice; si no, `fallback`)
};

// Protocolo 3: un estado cuantizado (posicion en pasos y giro empaquetado).
struct QState {
    std::int64_t p[3] = {0, 0, 0};
    std::uint64_t rot = 0;
    bool operator==(const QState& o) const { return p[0] == o.p[0] && p[1] == o.p[1] && p[2] == o.p[2] && rot == o.rot; }
};

QState quantize(const NetObject& o, double precision, int bits) {
    QState s;
    s.p[0] = quantizeCoord(o.position.x, precision);
    s.p[1] = quantizeCoord(o.position.y, precision);
    s.p[2] = quantizeCoord(o.position.z, precision);
    s.rot = packRotation(o.rotation, bits);
    return s;
}

// a es mas nuevo que b (secuencias de 16 bits que dan la vuelta).
bool newer16(std::uint16_t a, std::uint16_t b) { return static_cast<std::int16_t>(static_cast<std::uint16_t>(a - b)) > 0; }

std::string protocolMismatch(std::uint32_t server, std::uint32_t mine) {
    const auto name = [](std::uint32_t p) {
        return p == kProtocolDelta ? std::string("3, replicacion por deltas")
                                   : p == kProtocolVersion ? std::string("2, la replicacion de siempre") : std::to_string(p);
    };
    std::string text = "el servidor usa otra version de la red (protocolo " + name(server) + "; este juego " + name(mine) + ")";
    if ((server == kProtocolDelta && mine == kProtocolVersion) || (server == kProtocolVersion && mine == kProtocolDelta)) {
        text += ": usa la misma CVar net.Replication en el juego y en el servidor (o Network.configure igual en los dos)";
    } else {
        text += ": actualiza el juego o el servidor";
    }
    return text;
}

}  // namespace

// --- 3.0: cuantizacion, enteros variables y ajustes ----------------------------

std::int64_t quantizeCoord(double v, double precision) {
    if (!std::isfinite(v)) return 0;
    const double step = precision > 0.0 ? precision : 0.001;
    // Lo que cabe en un int64 (a 1 mm, mas de 4 millones de millones de km).
    return static_cast<std::int64_t>(std::clamp(std::round(v / step), -4.0e18, 4.0e18));
}

double dequantizeCoord(std::int64_t q, double precision) {
    return static_cast<double>(q) * (precision > 0.0 ? precision : 0.001);
}

std::uint64_t packRotation(const core::Quat& rotation, int bits) {
    bits = std::clamp(bits, 6, 15);
    core::Quat q = rotation;
    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w)) q = core::Quat{};
    q = core::normalize(q);
    const float c[4] = {q.x, q.y, q.z, q.w};
    int largest = 0;
    for (int i = 1; i < 4; ++i) {
        if (std::abs(c[i]) > std::abs(c[largest])) largest = i;
    }
    // q y -q son el mismo giro: el mayor siempre positivo (asi un giro igual da lo mismo).
    const float sign = c[largest] < 0.0f ? -1.0f : 1.0f;
    // Niveles 0..2^bits - 2: un numero impar, asi el 0 es exacto (identidad y giros de un eje).
    const std::uint64_t top = (std::uint64_t{1} << bits) - 2u;
    std::uint64_t packed = static_cast<std::uint64_t>(largest);
    int shift = 2;
    for (int i = 0; i < 4; ++i) {
        if (i == largest) continue;
        const float v = std::clamp(c[i] * sign * 1.41421356f, -1.0f, 1.0f);  // -1..1 (los otros son <= 1/raiz(2))
        const auto b = static_cast<std::uint64_t>(std::llround((v * 0.5f + 0.5f) * static_cast<float>(top)));
        packed |= std::min(b, top) << shift;
        shift += bits;
    }
    return packed;
}

core::Quat unpackRotation(std::uint64_t packed, int bits) {
    bits = std::clamp(bits, 6, 15);
    const std::uint64_t top = (std::uint64_t{1} << bits) - 2u;
    const std::uint64_t mask = (std::uint64_t{1} << bits) - 1u;
    const int largest = static_cast<int>(packed & 3u);
    float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float sum = 0.0f;
    int shift = 2;
    for (int i = 0; i < 4; ++i) {
        if (i == largest) continue;
        const std::uint64_t b = std::min((packed >> shift) & mask, top);
        const float v = (static_cast<float>(b) / static_cast<float>(top) * 2.0f - 1.0f) / 1.41421356f;
        c[i] = v;
        sum += v * v;
        shift += bits;
    }
    c[largest] = std::sqrt(std::max(1.0f - sum, 0.0f));
    core::Quat q;
    q.x = c[0];
    q.y = c[1];
    q.z = c[2];
    q.w = c[3];
    return core::normalize(q);
}

void putVarint(std::string& out, std::uint64_t v) {
    while (v >= 0x80u) {
        out.push_back(static_cast<char>((v & 0x7Fu) | 0x80u));
        v >>= 7;
    }
    out.push_back(static_cast<char>(v));
}

bool getVarint(const std::string& in, std::size_t& at, std::uint64_t& v) {
    v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (at >= in.size()) return false;
        const auto b = static_cast<std::uint8_t>(in[at++]);
        v |= static_cast<std::uint64_t>(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) return true;
    }
    return false;  // mas de 10 bytes: no es un numero
}

const char* rpcTargetName(RpcTarget target) {
    switch (target) {
        case RpcTarget::Server: return "Servidor";
        case RpcTarget::Owner: return "Dueno";
        case RpcTarget::All: return "Todos";
        case RpcTarget::Others: return "Otros";
        case RpcTarget::Client: return "Cliente";
    }
    return "?";
}

NetSettings NetSettings::fromCVars() {
    NetSettings s;
    s.delta = g_replication.get() != 0;
    s.position_precision = static_cast<double>(g_position_precision.get());
    s.rotation_bits = g_rotation_bits.get();
    s.snapshot_rate = g_snapshot_rate.get();
    s.bandwidth = static_cast<float>(g_bandwidth.get());
    s.interest_radius = g_interest_radius.get();
    s.priority_distance = g_priority_distance.get();
    s.rpc_rate = static_cast<float>(g_rpc_rate.get());
    s.rpc_max_bytes = static_cast<std::uint32_t>(g_rpc_max_bytes.get());
    return s;
}

// --- Valores -----------------------------------------------------------------------

NetValue::NetValue() = default;
NetValue::NetValue(const NetValue& other) = default;
NetValue::NetValue(NetValue&& other) noexcept = default;
NetValue& NetValue::operator=(const NetValue& other) = default;
NetValue& NetValue::operator=(NetValue&& other) noexcept = default;
NetValue::~NetValue() = default;

NetValue NetValue::boolean(bool b) {
    NetValue v;
    v.type = Type::Bool;
    v.flag = b;
    return v;
}
NetValue NetValue::num(double n) {
    NetValue v;
    v.type = Type::Number;
    v.number = n;
    return v;
}
NetValue NetValue::str(std::string s) {
    NetValue v;
    v.type = Type::String;
    v.text = std::move(s);
    return v;
}
NetValue NetValue::vec3(const core::Vec3& value) {
    NetValue v;
    v.type = Type::Vec3;
    v.vector = value;
    return v;
}

bool NetValue::operator==(const NetValue& o) const {
    if (type != o.type) return false;
    switch (type) {
        case Type::Nil: return true;
        case Type::Bool: return flag == o.flag;
        case Type::Number: return number == o.number;
        case Type::String: return text == o.text;
        case Type::Vec3: return vector.x == o.vector.x && vector.y == o.vector.y && vector.z == o.vector.z;
        case Type::Table: return entries == o.entries;
    }
    return false;
}

void encodeValue(std::string& out, const NetValue& value) {
    put8(out, static_cast<std::uint8_t>(value.type));
    switch (value.type) {
        case NetValue::Type::Nil: break;
        case NetValue::Type::Bool: put8(out, value.flag ? 1 : 0); break;
        case NetValue::Type::Number: putD(out, value.number); break;
        case NetValue::Type::String: putStr(out, value.text); break;
        case NetValue::Type::Vec3: putVec3(out, value.vector); break;
        case NetValue::Type::Table:
            put32(out, static_cast<std::uint32_t>(value.entries.size()));
            for (const auto& [k, v] : value.entries) {
                encodeValue(out, k);
                encodeValue(out, v);
            }
            break;
    }
}

bool decodeValue(const std::string& in, std::size_t& at, NetValue& out, int depth) {
    if (depth > kMaxDepth) return false;
    Reader r{in, at};
    const std::uint8_t tag = r.u8();
    if (!r.ok || tag > static_cast<std::uint8_t>(NetValue::Type::Table)) return false;
    out = NetValue{};
    out.type = static_cast<NetValue::Type>(tag);
    switch (out.type) {
        case NetValue::Type::Nil: break;
        case NetValue::Type::Bool: out.flag = r.u8() != 0; break;
        case NetValue::Type::Number: out.number = r.f64(); break;
        case NetValue::Type::String: out.text = r.str(); break;
        case NetValue::Type::Vec3: out.vector = r.vec3(); break;
        case NetValue::Type::Table: {
            const std::uint32_t count = r.u32();
            // Cada entrada ocupa al menos 2 bytes: no se reserva de mas.
            if (!r.ok || count > (in.size() - r.at) / 2) return false;
            at = r.at;
            out.entries.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i) {
                NetValue k, v;
                if (!decodeValue(in, at, k, depth + 1) || !decodeValue(in, at, v, depth + 1)) return false;
                out.entries.emplace_back(std::move(k), std::move(v));
            }
            return true;
        }
    }
    if (!r.ok) return false;
    at = r.at;
    return true;
}

// --- Posiciones absolutas ----------------------------------------------------------

void encodePosition(std::string& out, const NetPosition& p) {
    std::int16_t sx = 0, sy = 0, sz = 0;
    float rx = 0.0f, ry = 0.0f, rz = 0.0f;
    sectorOf(p.x, sx, rx);
    sectorOf(p.y, sy, ry);
    sectorOf(p.z, sz, rz);
    put16(out, static_cast<std::uint16_t>(sx));
    put16(out, static_cast<std::uint16_t>(sy));
    put16(out, static_cast<std::uint16_t>(sz));
    putF(out, rx);
    putF(out, ry);
    putF(out, rz);
}

bool decodePosition(const std::string& in, std::size_t& at, NetPosition& out) {
    Reader r{in, at};
    const NetPosition p = r.pos();
    if (!r.ok) return false;
    out = p;
    at = r.at;
    return true;
}

double distanceBetween(const NetPosition& a, const NetPosition& b) {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    const double dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// --- Sesion ------------------------------------------------------------------------

struct NetworkSession::Impl {
    ENetHost* host = nullptr;
    ENetPeer* server = nullptr;                   // cliente: el servidor
    std::map<std::uint32_t, ENetPeer*> peers;     // servidor: los clientes por id
    std::set<std::uint32_t> players;              // cliente: los jugadores que conoce
    std::uint32_t next_player = kServerId + 1;
    bool enet = false;
    // Cliente: cuando empezo a conectar (ENet tarda ~15 s en rendirse solo).
    std::chrono::steady_clock::time_point connect_start{};

    // --- 3.0 ---
    // Servidor (protocolo 3): lo que tiene cada cliente de cada objeto.
    struct Baseline {
        std::uint32_t seq = 0;
        QState state;
    };
    struct Sent {
        std::uint32_t seq = 0;
        QState state;
        double time = 0.0;
    };
    struct Replica {
        double tokens = -1.0;  // bytes que aun puede mandar (presupuesto; -1 = aun sin empezar)
        std::uint32_t next_seq = 1;
        std::unordered_map<std::uint32_t, Baseline> acked;   // net_id -> ultimo estado confirmado
        std::unordered_map<std::uint32_t, Sent> sent;        // net_id -> ultimo mandado (en vuelo)
        std::unordered_map<std::uint32_t, float> priority;   // net_id -> prioridad acumulada
        // Instantaneas mandadas y aun sin confirmar: seq -> (net_id, estado).
        std::deque<std::pair<std::uint32_t, std::vector<std::pair<std::uint32_t, QState>>>> pending;
    };
    // Servidor: cada cliente (capacidades, limite de RPC y replicacion).
    struct PeerInfo {
        std::uint32_t features = 0;
        bool known = false;   // ya se sabe lo que entiende (Hello, protocolo 3 o tiempo agotado)
        double joined = 0.0;  // hora de entrada (espera del Hello)
        std::vector<WaitingPacket> waiting;
        double rpc_tokens = -1.0;  // -1: aun sin usar (empieza con la rafaga entera)
        double rpc_time = 0.0;
        std::unordered_map<std::string, double> warned_at;  // RPC rechazado -> hora del ultimo aviso
        Replica rep;
    };
    std::map<std::uint32_t, PeerInfo> info;
    double snapshot_clock = 0.0;     // servidor: tiempo acumulado hacia la siguiente instantanea
    double last_replicate = -1.0;    // servidor: hora de la ultima vuelta de replicate()
    // Cliente (protocolo 3): lo recibido de cada objeto, para las bases.
    struct SnapObject {
        std::vector<std::pair<std::uint32_t, QState>> ring;  // (seq, estado), el ultimo al final
        std::uint32_t applied = 0;                            // seq del ultimo aplicado
        double newest_time = 0.0;  // hora del servidor del ultimo del anillo (la usa el spawn que llega despues)
    };
    std::unordered_map<std::uint32_t, SnapObject> snap;
    std::uint32_t snap_latest = 0;  // ultima instantanea recibida
    std::uint32_t snap_mask = 0;    // bit i: recibida la (snap_latest - 1 - i)
    std::uint32_t snap_prune = 0;   // instantaneas desde la ultima limpieza de `snap`
    bool ack_due = false;
    std::vector<std::uint32_t> resync;  // objetos de los que falta la base: que los mande enteros
    double snap_precision = 0.001;      // del Welcome del servidor
    int snap_bits = 10;
    // Mensajes secuenciados: los mios por nombre y lo ultimo recibido de cada remitente y nombre.
    std::map<std::string, std::uint16_t> send_seq;
    std::map<std::pair<std::uint32_t, std::string>, std::uint16_t> recv_seq;
    // Avisos que ya salieron una vez (no repetirlos cada frame).
    std::set<std::string> warned;
};

NetworkSession::NetworkSession() : impl_(std::make_unique<Impl>()) {}

NetworkSession::~NetworkSession() { close(); }

bool NetworkSession::host(std::uint16_t port, int max_players, std::string* error) {
    close();
    if (!acquireEnet()) {
        if (error) *error = "no se pudo iniciar la red (ENet)";
        return false;
    }
    impl_->enet = true;
    applySettings();
    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = port;
    const std::size_t clients = static_cast<std::size_t>(std::clamp(max_players - 1, 1, 4000));
    // Protocolo 2: los dos canales de siempre; el 3 anade el de las instantaneas.
    impl_->host = enet_host_create(&address, clients, protocol_ == kProtocolDelta ? kChannelsDelta : kChannelsClassic, 0, 0);
    if (impl_->host == nullptr) {
        if (error) *error = "no se pudo abrir el puerto " + std::to_string(port) + " (¿ya esta en uso?)";
        close();
        return false;
    }
    ignoreConnectionReset(impl_->host);
    role_ = NetRole::Server;
    local_id_ = kServerId;
    impl_->next_player = kServerId + 1;
    next_net_id_ = 1;
    return true;
}

bool NetworkSession::connect(const std::string& address_text, std::uint16_t port, std::string* error) {
    close();
    if (!acquireEnet()) {
        if (error) *error = "no se pudo iniciar la red (ENet)";
        return false;
    }
    impl_->enet = true;
    applySettings();
    const std::size_t channels = protocol_ == kProtocolDelta ? kChannelsDelta : kChannelsClassic;
    impl_->host = enet_host_create(nullptr, 1, channels, 0, 0);
    if (impl_->host == nullptr) {
        if (error) *error = "no se pudo crear el cliente";
        close();
        return false;
    }
    ignoreConnectionReset(impl_->host);
    ENetAddress address{};
    if (enet_address_set_host(&address, address_text.empty() ? "127.0.0.1" : address_text.c_str()) != 0) {
        if (error) *error = "direccion no valida: " + address_text;
        close();
        return false;
    }
    address.port = port;
    // El dato de la conexion lleva la version del protocolo (el servidor
    // rechaza las distintas; los juegos de la version 1 mandaban 0).
    impl_->server = enet_host_connect(impl_->host, &address, channels, protocol_);
    if (impl_->server == nullptr) {
        if (error) *error = "no se pudo conectar";
        close();
        return false;
    }
    enet_peer_timeout(impl_->server, 32, 5000, 10000);
    impl_->connect_start = std::chrono::steady_clock::now();
    role_ = NetRole::Client;
    local_id_ = 0;
    return true;
}

void NetworkSession::close() {
    if (impl_->host != nullptr) {
        // Avisar a los demas y dar un momento a que salga el aviso.
        if (role_ == NetRole::Client && impl_->server != nullptr) {
            enet_peer_disconnect(impl_->server, 0);
        } else {
            for (auto& [id, peer] : impl_->peers) enet_peer_disconnect(peer, 0);
        }
        enet_host_flush(impl_->host);
        ENetEvent event;
        for (int i = 0; i < 10 && enet_host_service(impl_->host, &event, 10) > 0;) {
            if (event.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(event.packet);
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) ++i;
        }
        enet_host_destroy(impl_->host);
        impl_->host = nullptr;
    }
    if (impl_->enet) {
        releaseEnet();
        impl_->enet = false;
    }
    impl_->server = nullptr;
    impl_->peers.clear();
    impl_->players.clear();
    impl_->info.clear();
    impl_->snap.clear();
    impl_->snap_latest = impl_->snap_mask = impl_->snap_prune = 0;
    impl_->ack_due = false;
    impl_->resync.clear();
    impl_->send_seq.clear();
    impl_->recv_seq.clear();
    impl_->snapshot_clock = 0.0;
    impl_->last_replicate = -1.0;
    impl_->warned.clear();
    server_features_ = 0;
    history_.clear();
    focus_.clear();
    delayed_.clear();
    send_rate_ = receive_rate_ = 0.0f;
    rate_time_ = 0.0;
    role_ = NetRole::None;
    local_id_ = 0;
    objects_.clear();
}

bool NetworkSession::connected() const {
    return role_ == NetRole::Server || (role_ == NetRole::Client && local_id_ != 0);
}

std::vector<std::uint32_t> NetworkSession::players() const {
    std::vector<std::uint32_t> out;
    if (role_ == NetRole::Server) {
        out.push_back(kServerId);
        for (const auto& [id, peer] : impl_->peers) out.push_back(id);
    } else if (role_ == NetRole::Client) {
        out.assign(impl_->players.begin(), impl_->players.end());
    }
    return out;
}

int NetworkSession::ping(std::uint32_t player) const {
    if (role_ == NetRole::Client) {
        return impl_->server != nullptr && player == kServerId ? static_cast<int>(impl_->server->roundTripTime) : 0;
    }
    const auto it = impl_->peers.find(player);
    return it != impl_->peers.end() ? static_cast<int>(it->second->roundTripTime) : 0;
}

const NetObject* NetworkSession::object(std::uint32_t net_id) const {
    const auto it = objects_.find(net_id);
    return it != objects_.end() ? &it->second : nullptr;
}

bool NetworkSession::owns(std::uint32_t net_id) const {
    const NetObject* o = object(net_id);
    return o != nullptr && local_id_ != 0 && o->owner == local_id_;
}

std::vector<NetEvent> NetworkSession::takeEvents() {
    std::vector<NetEvent> out;
    out.swap(events_);
    return out;
}

// Con el simulador de red los paquetes esperan (y los no fiables se pierden).
void NetworkSession::sendRaw(std::uint32_t to, const std::string& data, bool reliable) {
    if (g_sim_latency > 0 || g_sim_jitter > 0 || g_sim_loss > 0) {
        static std::mt19937 rng{1234u};
        if (!reliable && static_cast<int>(rng() % 100u) < g_sim_loss) return;
        const double jitter = g_sim_jitter > 0 ? static_cast<double>(rng() % static_cast<unsigned>(g_sim_jitter + 1)) : 0.0;
        delayed_.push_back(Delayed{sessionClock() + (g_sim_latency + jitter) / 1000.0, to, false, 0, data, reliable});
        return;
    }
    sendNow(to, data, reliable);
}

void NetworkSession::sendNow(std::uint32_t to, const std::string& data, bool reliable) {
    ENetPeer* peer = nullptr;
    if (role_ == NetRole::Client) {
        peer = impl_->server;
    } else if (const auto it = impl_->peers.find(to); it != impl_->peers.end()) {
        peer = it->second;
    }
    if (peer == nullptr) return;
    ENetPacket* packet = enet_packet_create(data.data(), data.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
    enet_peer_send(peer, reliable ? kChannelReliable : kChannelFast, packet);
}

void NetworkSession::broadcastRaw(const std::string& data, bool reliable, std::uint32_t except) {
    if (role_ != NetRole::Server) return;
    if (g_sim_latency > 0 || g_sim_jitter > 0 || g_sim_loss > 0) {
        static std::mt19937 rng{4321u};
        if (!reliable && static_cast<int>(rng() % 100u) < g_sim_loss) return;
        const double jitter = g_sim_jitter > 0 ? static_cast<double>(rng() % static_cast<unsigned>(g_sim_jitter + 1)) : 0.0;
        delayed_.push_back(Delayed{sessionClock() + (g_sim_latency + jitter) / 1000.0, 0, true, except, data, reliable});
        return;
    }
    broadcastNow(data, reliable, except);
}

void NetworkSession::broadcastNow(const std::string& data, bool reliable, std::uint32_t except) {
    if (role_ != NetRole::Server) return;
    for (const auto& [id, peer] : impl_->peers) {
        if (id == except) continue;
        ENetPacket* packet = enet_packet_create(data.data(), data.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        enet_peer_send(peer, reliable ? kChannelReliable : kChannelFast, packet);
    }
}

void NetworkSession::send(const std::string& name, const NetValue& value, std::uint32_t target) {
    if (!connected()) return;
    std::string data;
    put8(data, kUser);
    put32(data, local_id_);
    put32(data, target);
    putStr(data, name);
    encodeValue(data, value);
    if (role_ == NetRole::Client) {
        if (target != local_id_) sendRaw(kServerId, data, true);
    } else if (target == kEveryone) {
        broadcastRaw(data, true);
    } else if (target != kServerId) {
        sendRaw(target, data, true);
    }
}

void NetworkSession::sendFast(const std::string& name, const NetValue& value, std::uint32_t target) {
    if (!connected()) return;
    std::string data;
    put8(data, kUser);
    put32(data, local_id_);
    put32(data, target);
    putStr(data, name);
    encodeValue(data, value);
    if (role_ == NetRole::Client) {
        if (target != local_id_) sendRaw(kServerId, data, false);
    } else if (target == kEveryone) {
        broadcastRaw(data, false);
    } else if (target != kServerId) {
        sendRaw(target, data, false);
    }
}

std::uint32_t NetworkSession::spawn(const std::string& prefab, const NetPosition& position, const core::Quat& rotation,
                                    std::uint32_t owner) {
    if (role_ != NetRole::Server) return 0;
    const std::uint32_t id = next_net_id_++;
    NetObject& o = objects_[id];
    o.owner = owner == 0 ? kServerId : owner;
    o.prefab = prefab;
    o.position = position;
    o.rotation = rotation;
    std::string data;
    put8(data, kSpawn);
    put32(data, id);
    put32(data, o.owner);
    putStr(data, prefab);
    encodePosition(data, position);
    putQuat(data, rotation);
    broadcastRaw(data, true);
    return id;
}

void NetworkSession::despawn(std::uint32_t net_id) {
    if (role_ != NetRole::Server || objects_.erase(net_id) == 0) return;
    history_.erase(net_id);  // su historial (lagCompensatedRaycast) ya no sirve
    for (auto& [id, peer] : impl_->info) {
        peer.rep.acked.erase(net_id);
        peer.rep.sent.erase(net_id);
        peer.rep.priority.erase(net_id);
    }
    std::string data;
    put8(data, kDespawn);
    put32(data, net_id);
    broadcastRaw(data, true);
}

void NetworkSession::sendTransform(std::uint32_t net_id, const NetPosition& position, const core::Quat& rotation) {
    const auto it = objects_.find(net_id);
    if (it == objects_.end() || !connected()) return;
    // Solo el dueno (o el servidor, que manda en todo lo que es suyo).
    if (it->second.owner != local_id_) return;
    it->second.position = position;
    it->second.rotation = rotation;
    record(net_id, position, rotation);
    std::string data;
    put8(data, kTransform);
    put32(data, net_id);
    putF(data, static_cast<float>(time()));
    encodePosition(data, position);
    putQuatPacked(data, rotation);
    if (role_ == NetRole::Client) {
        sendRaw(kServerId, data, false);
    } else {
        if (it->second.owner == local_id_) focus_[local_id_] = position;
        // Protocolo 3: lo llevan las instantaneas (replicate), con deltas y presupuesto.
        if (protocol_ != kProtocolDelta) forwardTransform(data, 0, net_id);
    }
}

double NetworkSession::time() const { return sessionClock(); }

void NetworkSession::sendVoice(const std::string& frame) {
    if (!connected() || frame.empty()) return;
    std::string data;
    put8(data, kVoice);
    put32(data, local_id_);
    data += frame;
    if (role_ == NetRole::Client) sendRaw(kServerId, data, false);
    else broadcastRaw(data, false);
}

void NetworkSession::setRelevance(std::uint32_t net_id, float meters) {
    if (const auto it = objects_.find(net_id); it != objects_.end()) it->second.relevance = std::max(meters, 0.0f);
}

void NetworkSession::setMaxSpeed(std::uint32_t net_id, float meters_per_second) {
    if (const auto it = objects_.find(net_id); it != objects_.end()) it->second.max_speed = std::max(meters_per_second, 0.0f);
}

void NetworkSession::record(std::uint32_t net_id, const NetPosition& position, const core::Quat& rotation) {
    std::vector<HistorySample>& h = history_[net_id];
    const double now = time();
    h.push_back(HistorySample{now, position, rotation});
    std::size_t drop = 0;
    while (drop < h.size() && now - h[drop].time > kHistorySeconds) ++drop;
    if (drop > 0) h.erase(h.begin(), h.begin() + static_cast<std::ptrdiff_t>(drop));
}

bool NetworkSession::positionAt(std::uint32_t net_id, float seconds_ago, NetPosition& position, core::Quat& rotation) const {
    const auto it = history_.find(net_id);
    if (it == history_.end() || it->second.empty()) {
        const NetObject* o = object(net_id);
        if (o == nullptr) return false;
        position = o->position;
        rotation = o->rotation;
        return true;
    }
    const std::vector<HistorySample>& h = it->second;
    const double t = time() - std::max(seconds_ago, 0.0f);
    if (t <= h.front().time) {
        position = h.front().position;
        rotation = h.front().rotation;
        return true;
    }
    for (std::size_t i = 1; i < h.size(); ++i) {
        if (h[i].time < t) continue;
        const double span = h[i].time - h[i - 1].time;
        const double a = span > 1e-6 ? (t - h[i - 1].time) / span : 1.0;
        const NetPosition& p0 = h[i - 1].position;
        const NetPosition& p1 = h[i].position;
        position = NetPosition{p0.x + (p1.x - p0.x) * a, p0.y + (p1.y - p0.y) * a, p0.z + (p1.z - p0.z) * a};
        rotation = core::slerp(h[i - 1].rotation, h[i].rotation, static_cast<float>(a));
        return true;
    }
    position = h.back().position;
    rotation = h.back().rotation;
    return true;
}

float NetworkSession::packetLoss(std::uint32_t player) const {
    const ENetPeer* peer = nullptr;
    if (role_ == NetRole::Client) {
        peer = player == kServerId ? impl_->server : nullptr;
    } else if (const auto it = impl_->peers.find(player); it != impl_->peers.end()) {
        peer = it->second;
    }
    return peer != nullptr ? static_cast<float>(peer->packetLoss) / static_cast<float>(ENET_PEER_PACKET_LOSS_SCALE) : 0.0f;
}

bool NetworkSession::relevantTo(const NetObject& o, std::uint32_t player) const {
    if (o.relevance <= 0.0f || o.owner == player) return true;
    const auto f = focus_.find(player);
    if (f == focus_.end()) return true;  // aun no sabemos donde esta
    return distanceBetween(o.position, f->second) <= static_cast<double>(o.relevance);
}

// Servidor: la posicion a cada jugador que la tenga cerca (menos a `from`).
void NetworkSession::forwardTransform(const std::string& data, std::uint32_t from, std::uint32_t net_id) {
    const auto it = objects_.find(net_id);
    if (it == objects_.end()) return;
    if (it->second.relevance <= 0.0f) {
        broadcastRaw(data, false, from);
        return;
    }
    for (const auto& [id, peer] : impl_->peers) {
        (void)peer;
        if (id == from || !relevantTo(it->second, id)) continue;
        sendRaw(id, data, false);
    }
}

void NetworkSession::setVar(std::uint32_t net_id, const std::string& key, const NetValue& value) {
    const auto it = objects_.find(net_id);
    if (it == objects_.end() || !connected()) return;
    if (it->second.owner != local_id_ && role_ != NetRole::Server) return;
    it->second.vars[key] = value;
    std::string data;
    put8(data, kVar);
    put32(data, net_id);
    putStr(data, key);
    encodeValue(data, value);
    if (role_ == NetRole::Client) {
        sendRaw(kServerId, data, true);
    } else {
        broadcastRaw(data, true);
    }
}

void NetworkSession::loadScene(const std::string& scene) {
    if (role_ != NetRole::Server) return;
    objects_.clear();
    history_.clear();
    // Las secuencias siguen (el cliente compara con la ultima que vio).
    for (auto& [id, peer] : impl_->info) {
        peer.rep.acked.clear();
        peer.rep.sent.clear();
        peer.rep.priority.clear();
        peer.rep.pending.clear();
    }
    std::string data;
    put8(data, kScene);
    putStr(data, scene);
    broadcastRaw(data, true);
}

void NetworkSession::despawnOwnedBy(std::uint32_t player) {
    std::vector<std::uint32_t> gone;
    for (const auto& [id, o] : objects_) {
        if (o.owner == player) gone.push_back(id);
    }
    for (const std::uint32_t id : gone) {
        despawn(id);
        NetEvent e;
        e.type = NetEvent::Type::Despawn;
        e.net_id = id;
        events_.push_back(std::move(e));
    }
}

void NetworkSession::update() {
    if (impl_->host == nullptr) return;
    // Sin respuesta del servidor en unos segundos: no hay nadie ahi.
    if (connecting() && std::chrono::steady_clock::now() - impl_->connect_start > std::chrono::seconds(kConnectTimeoutSeconds)) {
        close();
        NetEvent e;
        e.type = NetEvent::Type::Disconnected;
        e.text = "no se pudo conectar con el servidor (no responde)";
        events_.push_back(std::move(e));
        return;
    }
    ENetEvent event;
    while (impl_->host != nullptr && enet_host_service(impl_->host, &event, 0) > 0) {
        switch (event.type) {
            case ENET_EVENT_TYPE_CONNECT: {
                if (role_ != NetRole::Server) break;  // el cliente espera su Welcome
                // Otra version del protocolo (los de la 1 mandan 0): fuera, con
                // el motivo en el dato de la desconexion. Sin id (no es jugador).
                if (event.data != protocol_) {
                    enet_peer_disconnect(event.peer, kRejectProtocol | (protocol_ & 0xFFFFu));
                    warn("un jugador con otra version de la red (protocolo " + std::to_string(event.data) +
                         ") intento entrar; este servidor usa el " + std::to_string(protocol_));
                    break;
                }
                const std::uint32_t id = impl_->next_player++;
                event.peer->data = reinterpret_cast<void*>(static_cast<std::uintptr_t>(id));
                enet_peer_timeout(event.peer, 32, 5000, 10000);
                impl_->peers[id] = event.peer;
                // 3.0: lo que entiende se sabe con su Hello (protocolo 2) o ya (protocolo 3).
                Impl::PeerInfo& peer_info = impl_->info[id];
                peer_info = Impl::PeerInfo{};
                peer_info.joined = time();
                if (protocol_ == kProtocolDelta || legacy_) {
                    peer_info.known = true;
                    peer_info.features = legacy_ ? 0u : kFeaturesAll;
                }
                // Al nuevo: su id y quien esta.
                std::string welcome;
                put8(welcome, kWelcome);
                put32(welcome, id);
                const std::vector<std::uint32_t> list = players();
                put32(welcome, static_cast<std::uint32_t>(list.size()));
                for (const std::uint32_t p : list) put32(welcome, p);
                put32(welcome, protocol_);  // version 2: al final (la 1 no la llevaba)
                if (!legacy_) {
                    // 3.0: lo que sabe hacer este servidor (un cliente anterior no lo lee) y,
                    // con el protocolo 3, la cuantizacion de las instantaneas.
                    put32(welcome, kFeaturesAll);
                    if (protocol_ == kProtocolDelta) {
                        putD(welcome, settings_.position_precision);
                        put8(welcome, static_cast<std::uint8_t>(std::clamp(settings_.rotation_bits, 6, 15)));
                        putF(welcome, settings_.snapshot_rate);
                    }
                }
                sendRaw(id, welcome, true);
                // A los demas: entra uno.
                std::string join;
                put8(join, kJoin);
                put32(join, id);
                broadcastRaw(join, true, id);
                // Lo que ya existe.
                for (const auto& [net_id, o] : objects_) {
                    std::string spawn_data;
                    put8(spawn_data, kSpawn);
                    put32(spawn_data, net_id);
                    put32(spawn_data, o.owner);
                    putStr(spawn_data, o.prefab);
                    encodePosition(spawn_data, o.position);
                    putQuat(spawn_data, o.rotation);
                    sendRaw(id, spawn_data, true);
                    for (const auto& [key, value] : o.vars) {
                        std::string var;
                        put8(var, kVar);
                        put32(var, net_id);
                        putStr(var, key);
                        encodeValue(var, value);
                        sendRaw(id, var, true);
                    }
                }
                NetEvent e;
                e.type = NetEvent::Type::PlayerJoined;
                e.peer = id;
                events_.push_back(std::move(e));
                break;
            }
            case ENET_EVENT_TYPE_RECEIVE: {
                const std::string data(reinterpret_cast<const char*>(event.packet->data), event.packet->dataLength);
                const std::uint32_t from = role_ == NetRole::Server ? peerId(event.peer) : kServerId;
                enet_packet_destroy(event.packet);
                handlePacket(from, data);
                break;
            }
            case ENET_EVENT_TYPE_DISCONNECT: {
                if (role_ == NetRole::Server) {
                    const std::uint32_t id = peerId(event.peer);
                    if (id == 0) break;  // rechazado al conectar (otra version): nunca fue jugador
                    impl_->peers.erase(id);
                    impl_->info.erase(id);
                    focus_.erase(id);
                    std::erase_if(impl_->recv_seq, [id](const auto& entry) { return entry.first.first == id; });
                    despawnOwnedBy(id);
                    std::string leave;
                    put8(leave, kLeave);
                    put32(leave, id);
                    broadcastRaw(leave, true);
                    NetEvent e;
                    e.type = NetEvent::Type::PlayerLeft;
                    e.peer = id;
                    events_.push_back(std::move(e));
                } else {
                    NetEvent e;
                    e.type = NetEvent::Type::Disconnected;
                    e.text = local_id_ == 0 ? "no se pudo conectar con el servidor" : "se perdio la conexion con el servidor";
                    if ((event.data & 0xFFFF0000u) == kRejectProtocol) {
                        e.text = protocolMismatch(event.data & 0xFFFFu, protocol_);
                    }
                    impl_->server = nullptr;
                    events_.push_back(std::move(e));
                    // Cerrar sin perder el evento.
                    std::vector<NetEvent> keep;
                    keep.swap(events_);
                    close();
                    events_ = std::move(keep);
                    return;
                }
                break;
            }
            default:
                break;
        }
    }
    // Simulador de red: lo que ya cumplio su retraso.
    if (!delayed_.empty() && impl_->host != nullptr) {
        const double now = time();
        std::vector<Delayed> keep;
        for (Delayed& d : delayed_) {
            if (d.at > now) {
                keep.push_back(std::move(d));
                continue;
            }
            if (d.broadcast) broadcastNow(d.data, d.reliable, d.except);
            else sendNow(d.to, d.data, d.reliable);
        }
        delayed_.swap(keep);
    }
    // 3.0: clientes que no contestaron al Welcome con su Hello (motor
    // anterior), las instantaneas del servidor y los ack del cliente.
    if (impl_->host != nullptr && role_ == NetRole::Server) {
        const double now = time();
        for (auto& [id, peer_info] : impl_->info) {
            if (peer_info.known || now - peer_info.joined < hello_timeout_) continue;
            peer_info.known = true;
            peer_info.features = 0;
            for (const WaitingPacket& w : peer_info.waiting) {
                if (!w.fallback.empty()) sendRaw(id, w.fallback, w.fallback_reliable);
            }
            const bool lost_rpc = std::any_of(peer_info.waiting.begin(), peer_info.waiting.end(),
                                              [](const WaitingPacket& w) { return w.fallback.empty(); });
            peer_info.waiting.clear();
            if (lost_rpc && impl_->warned.insert("rpc-legacy-" + std::to_string(id)).second) {
                warn("el jugador " + std::to_string(id) + " usa una version anterior del motor: no recibe RPC");
            }
        }
        if (protocol_ == kProtocolDelta) replicate();
    } else if (impl_->host != nullptr && role_ == NetRole::Client && protocol_ == kProtocolDelta) {
        sendSnapshotAck();
    }
    if (impl_->host != nullptr) {
        enet_host_flush(impl_->host);
        bytes_sent_ = impl_->host->totalSentData;
        bytes_received_ = impl_->host->totalReceivedData;
        const double now = time();
        if (rate_time_ <= 0.0) {
            rate_time_ = now;
            rate_sent_ = bytes_sent_;
            rate_received_ = bytes_received_;
        } else if (now - rate_time_ >= 1.0) {
            const double span = now - rate_time_;
            send_rate_ = static_cast<float>(static_cast<double>(bytes_sent_ - rate_sent_) / span);
            receive_rate_ = static_cast<float>(static_cast<double>(bytes_received_ - rate_received_) / span);
            rate_time_ = now;
            rate_sent_ = bytes_sent_;
            rate_received_ = bytes_received_;
        }
    }
}

void NetworkSession::receiveForTest(NetRole role, std::uint32_t from, const std::string& data) {
    if (impl_->host != nullptr) return;  // con red de verdad, no
    role_ = role;
    handlePacket(from, data);
}

void NetworkSession::handlePacket(std::uint32_t from, const std::string& data) {
    Reader r{data};
    const std::uint8_t kind = r.u8();
    const bool server = role_ == NetRole::Server;
    // Haciendo de motor anterior (pruebas): lo nuevo no se entiende (y se cuenta).
    if (legacy_ && kind >= kRpc) {
        ++stats_.unknown_packets;
        return;
    }
    switch (kind) {
        case kWelcome: {
            if (server) return;
            const std::uint32_t id = r.u32();
            const std::uint32_t count = r.u32();
            std::set<std::uint32_t> list;
            for (std::uint32_t i = 0; i < count && r.ok; ++i) list.insert(r.u32());
            // La version del servidor va al final (un servidor de la version 1
            // no la manda): con otra, fuera (sus posiciones no se entienden).
            const std::uint32_t server_protocol = r.u32();
            if (!r.ok || server_protocol != protocol_) {
                NetEvent e;
                e.type = NetEvent::Type::Disconnected;
                e.text = protocolMismatch(r.ok ? server_protocol : 1u, protocol_);
                close();  // no toca events_
                events_.push_back(std::move(e));
                return;
            }
            // 3.0: lo que sabe hacer el servidor (uno anterior, o el de Node de
            // Horizonz, no lo manda: entonces nada nuevo le llega).
            server_features_ = 0;
            if (r.at + 4 <= data.size()) {
                server_features_ = r.u32() & kFeaturesAll;
                if (protocol_ == kProtocolDelta) {
                    const double precision = r.f64();
                    const std::uint8_t bits = r.u8();
                    const float rate = r.f32();
                    (void)rate;
                    if (r.ok && precision > 0.0 && std::isfinite(precision)) impl_->snap_precision = precision;
                    if (r.ok) impl_->snap_bits = std::clamp(static_cast<int>(bits), 6, 15);
                }
            }
            if (protocol_ == kProtocolDelta) server_features_ = kFeaturesAll;
            if (legacy_) server_features_ = 0;
            // Y lo mio, solo a un servidor que pregunto (al de antes, nada).
            if (server_features_ != 0 && !legacy_ && protocol_ != kProtocolDelta) {
                std::string hello;
                put8(hello, kHello);
                put32(hello, kFeaturesAll);
                sendRaw(kServerId, hello, true);
            }
            local_id_ = id;
            impl_->players = std::move(list);
            impl_->players.insert(local_id_);
            NetEvent e;
            e.type = NetEvent::Type::Connected;
            e.peer = local_id_;
            events_.push_back(std::move(e));
            return;
        }
        case kJoin:
        case kLeave: {
            if (server) return;
            const std::uint32_t id = r.u32();
            if (kind == kJoin) impl_->players.insert(id);
            else impl_->players.erase(id);
            NetEvent e;
            e.type = kind == kJoin ? NetEvent::Type::PlayerJoined : NetEvent::Type::PlayerLeft;
            e.peer = id;
            events_.push_back(std::move(e));
            return;
        }
        case kUser: {
            std::uint32_t sender = r.u32();
            const std::uint32_t target = r.u32();
            NetEvent e;
            e.type = NetEvent::Type::Message;
            e.text = r.str();
            std::size_t at = r.at;
            if (!r.ok || !decodeValue(data, at, e.value)) return;
            if (server) {
                sender = from;  // el cliente no puede hacerse pasar por otro
                // Reenviar con el remitente de verdad.
                std::string relay;
                put8(relay, kUser);
                put32(relay, sender);
                put32(relay, target);
                putStr(relay, e.text);
                encodeValue(relay, e.value);
                if (target == kEveryone) {
                    broadcastRaw(relay, true, sender);
                } else if (target != kServerId) {
                    if (target != sender) sendRaw(target, relay, true);
                    return;  // no era para el servidor
                }
            }
            e.peer = sender;
            events_.push_back(std::move(e));
            return;
        }
        case kSpawn: {
            if (server) return;
            NetEvent e;
            e.type = NetEvent::Type::Spawn;
            e.net_id = r.u32();
            e.owner = r.u32();
            e.text = r.str();
            e.position = r.pos();
            e.rotation = r.quat();
            if (!r.ok) return;
            NetObject& o = objects_[e.net_id];
            o.owner = e.owner;
            o.prefab = e.text;
            o.position = e.position;
            o.rotation = e.rotation;
            const std::uint32_t spawned = e.net_id;
            events_.push_back(std::move(e));
            // Protocolo 3: una instantanea pudo llegar antes que el spawn (otro
            // canal): su estado, que es mas nuevo, se aplica ya.
            if (const auto s = impl_->snap.find(spawned); s != impl_->snap.end() && !s->second.ring.empty()) {
                const QState& q = s->second.ring.back().second;
                NetEvent t;
                t.type = NetEvent::Type::Transform;
                t.net_id = spawned;
                t.position = NetPosition{dequantizeCoord(q.p[0], impl_->snap_precision), dequantizeCoord(q.p[1], impl_->snap_precision),
                                         dequantizeCoord(q.p[2], impl_->snap_precision)};
                t.rotation = unpackRotation(q.rot, impl_->snap_bits);
                // La hora del servidor de esa instantanea, como las demas de este
                // objeto (con la hora local, la interpolacion de NetworkApi
                // mezclaria dos relojes y se quedaria extrapolando).
                t.time = s->second.newest_time;
                o.position = t.position;
                o.rotation = t.rotation;
                s->second.applied = s->second.ring.back().first;
                events_.push_back(std::move(t));
            }
            return;
        }
        case kDespawn: {
            if (server) return;
            NetEvent e;
            e.type = NetEvent::Type::Despawn;
            e.net_id = r.u32();
            if (!r.ok) return;
            objects_.erase(e.net_id);
            history_.erase(e.net_id);
            impl_->snap.erase(e.net_id);
            std::erase(impl_->resync, e.net_id);  // ya no hay que pedirlo entero
            events_.push_back(std::move(e));
            return;
        }
        case kTransform: {
            NetEvent e;
            e.type = NetEvent::Type::Transform;
            e.net_id = r.u32();
            e.time = static_cast<double>(r.f32());
            e.position = r.pos();
            e.rotation = unpackQuat(r.u32());
            if (!r.ok) return;
            const auto it = objects_.find(e.net_id);
            if (it == objects_.end()) return;
            // El servidor solo acepta la posicion del dueno.
            if (server && it->second.owner != from) return;
            if (it->second.owner == local_id_) return;  // lo mio lo muevo yo
            if (server && it->second.max_speed > 0.0f) {
                // Movimiento imposible (trampa o error): se corrige al dueno.
                const double now = time();
                const double dt = it->second.last_time < 0.0 ? 1.0 : std::max(now - it->second.last_time, 1.0 / 120.0);
                const double limit = static_cast<double>(it->second.max_speed) * 1.5 * dt + 1.0;
                if (it->second.last_time >= 0.0 && distanceBetween(e.position, it->second.position) > limit) {
                    std::string fix;
                    put8(fix, kCorrect);
                    put32(fix, e.net_id);
                    encodePosition(fix, it->second.position);
                    putQuat(fix, it->second.rotation);
                    sendRaw(from, fix, true);
                    return;
                }
                it->second.last_time = now;
            }
            it->second.position = e.position;
            it->second.rotation = e.rotation;
            record(e.net_id, e.position, e.rotation);
            if (server) {
                if (it->second.owner == from) focus_[from] = e.position;
                // Protocolo 3: a los demas les llega en las instantaneas.
                if (protocol_ != kProtocolDelta) forwardTransform(data, from, e.net_id);
            }
            events_.push_back(std::move(e));
            return;
        }
        case kVoice: {
            NetEvent e;
            e.type = NetEvent::Type::Voice;
            e.peer = r.u32();
            if (!r.ok || data.size() <= r.at) return;
            if (server) {
                e.peer = from;  // el servidor sabe quien lo mando de verdad
                std::string relay = data;
                std::memcpy(relay.data() + 1, &from, 4);
                broadcastRaw(relay, false, from);
            }
            e.text = data.substr(r.at);
            events_.push_back(std::move(e));
            return;
        }
        case kCorrect: {
            if (server) return;
            NetEvent e;
            e.type = NetEvent::Type::Correction;
            e.net_id = r.u32();
            e.position = r.pos();
            e.rotation = r.quat();
            if (!r.ok) return;
            if (const auto it = objects_.find(e.net_id); it != objects_.end()) {
                it->second.position = e.position;
                it->second.rotation = e.rotation;
            }
            events_.push_back(std::move(e));
            return;
        }
        case kVar: {
            NetEvent e;
            e.type = NetEvent::Type::Var;
            e.net_id = r.u32();
            e.text = r.str();
            std::size_t at = r.at;
            if (!r.ok || !decodeValue(data, at, e.value)) return;
            const auto it = objects_.find(e.net_id);
            if (it == objects_.end()) return;
            if (server && it->second.owner != from) return;
            it->second.vars[e.text] = e.value;
            if (server) broadcastRaw(data, true, from);
            events_.push_back(std::move(e));
            return;
        }
        case kScene: {
            if (server) return;
            NetEvent e;
            e.type = NetEvent::Type::Scene;
            e.text = r.str();
            if (!r.ok) return;
            objects_.clear();
            history_.clear();
            impl_->snap.clear();
            impl_->resync.clear();
            events_.push_back(std::move(e));
            return;
        }
        // --- 3.0 ---
        case kHello: {
            if (!server) return;
            const std::uint32_t features = r.u32();
            if (!r.ok) return;
            const auto it = impl_->info.find(from);
            if (it == impl_->info.end() || legacy_) return;
            Impl::PeerInfo& peer_info = it->second;
            peer_info.features = features & kFeaturesAll;
            peer_info.known = true;
            // Lo que esperaba su respuesta, en orden: lo que entiende tal cual y
            // lo demas como lo de antes (o nada, si es un RPC).
            std::vector<WaitingPacket> waiting;
            waiting.swap(peer_info.waiting);
            bool lost_rpc = false;
            for (const WaitingPacket& w : waiting) {
                if ((peer_info.features & w.feature) == w.feature) sendPacket(from, w.data, w.channel, w.flags);
                else if (!w.fallback.empty()) sendRaw(from, w.fallback, w.fallback_reliable);
                else lost_rpc = true;
            }
            if (lost_rpc && impl_->warned.insert("rpc-legacy-" + std::to_string(from)).second) {
                warn("el jugador " + std::to_string(from) + " usa una version anterior del motor: no recibe RPC");
            }
            return;
        }
        case kUserEx: {
            const auto mode = static_cast<SendMode>(r.u8());
            std::uint32_t sender = r.u32();
            const std::uint32_t target = r.u32();
            const std::uint16_t seq = r.u16();
            NetEvent e;
            e.type = NetEvent::Type::Message;
            e.text = r.str();
            std::size_t at = r.at;
            if (!r.ok || static_cast<std::uint8_t>(mode) > static_cast<std::uint8_t>(SendMode::Sequenced) ||
                !decodeValue(data, at, e.value)) {
                return;
            }
            if (server) sender = from;  // el cliente no puede hacerse pasar por otro
            // Secuenciado: lo viejo que llega tarde (detras de uno mas nuevo) se tira.
            if (mode == SendMode::Sequenced && !freshSequence(sender, e.text, seq)) {
                ++stats_.stale_dropped;
                return;
            }
            if (server) {
                relayUser(sender, target, mode, seq, e.text, e.value);
                if (target != kEveryone && target != kServerId) return;  // no era para el servidor
            }
            e.peer = sender;
            events_.push_back(std::move(e));
            return;
        }
        case kRpc: {
            const std::uint8_t flags = r.u8();
            std::uint32_t sender = r.u32();
            const std::uint32_t net_id = r.u32();
            const auto target = static_cast<RpcTarget>(r.u8());
            const std::uint32_t client = r.u32();
            const std::string name = r.str();
            NetValue args;
            std::size_t at = r.at;
            if (!r.ok || static_cast<std::uint8_t>(target) > static_cast<std::uint8_t>(RpcTarget::Client) ||
                !decodeValue(data, at, args)) {
                return;
            }
            const bool reliable = (flags & kRpcReliable) != 0;
            if (!server) {
                // Del servidor (ya validado): a los scripts del objeto.
                deliverRpc(sender, net_id, name, args);
                return;
            }
            // En el servidor, quien lo pide es la conexion (no lo que diga el paquete).
            Impl::PeerInfo* peer_info = nullptr;
            if (const auto it = impl_->info.find(from); it != impl_->info.end()) peer_info = &it->second;
            const auto reject = [&](const std::string& why) {
                ++stats_.rpc_rejected;
                // Un aviso por segundo de cada RPC y jugador como mucho (uno que insiste no llena la consola).
                const double now = time();
                if (peer_info != nullptr) {
                    if (peer_info->warned_at.size() > 256) peer_info->warned_at.clear();
                    const auto last = peer_info->warned_at.find(name);
                    if (last != peer_info->warned_at.end() && now - last->second < 1.0) return;
                    peer_info->warned_at[name] = now;
                }
                warn("RPC \"" + name + "\" del jugador " + std::to_string(from) + " rechazado: " + why);
            };
            // Tamano y limite por conexion (cubeta: rpc_rate por segundo, rafaga del doble).
            if (settings_.rpc_max_bytes > 0 && data.size() > settings_.rpc_max_bytes + 32u) {
                reject("demasiado grande (" + std::to_string(data.size()) + " bytes; net.RpcMaxBytes " +
                       std::to_string(settings_.rpc_max_bytes) + ")");
                return;
            }
            if (settings_.rpc_rate > 0.0f && peer_info != nullptr) {
                const double now = time();
                const double burst = static_cast<double>(settings_.rpc_rate) * 2.0;
                if (peer_info->rpc_tokens < 0.0) {
                    peer_info->rpc_tokens = burst;
                } else {
                    peer_info->rpc_tokens = std::min(burst, peer_info->rpc_tokens + (now - peer_info->rpc_time) * settings_.rpc_rate);
                }
                peer_info->rpc_time = now;
                if (peer_info->rpc_tokens < 1.0) {
                    ++stats_.rpc_rate_limited;
                    reject("demasiados por segundo (net.RpcRateLimit " + std::to_string(static_cast<int>(settings_.rpc_rate)) + ")");
                    return;
                }
                peer_info->rpc_tokens -= 1.0;
            }
            const auto object = objects_.find(net_id);
            if (object == objects_.end()) {
                reject("no existe el objeto de red " + std::to_string(net_id));
                return;
            }
            // Quien puede pedirlo: los RPC publicos del objeto, la regla del nombre o (por defecto) su dueno.
            RpcPermission permission = rpcPermission(name);
            if (std::find(object->second.public_rpcs.begin(), object->second.public_rpcs.end(), name) !=
                object->second.public_rpcs.end()) {
                permission = RpcPermission::Anyone;
            }
            if (permission == RpcPermission::ServerOnly) {
                reject("solo el servidor puede pedirlo");
                return;
            }
            if (permission == RpcPermission::Owner && object->second.owner != from) {
                reject("no es el dueno del objeto (Network.rpcPermission o los RPC publicos del objeto lo abren)");
                return;
            }
            routeRpc(from, net_id, target, client, std::string(), name, args, reliable);
            return;
        }
        case kSnapshot: {
            if (server || protocol_ != kProtocolDelta) return;
            readSnapshot(data);
            return;
        }
        case kSnapshotAck: {
            if (!server || protocol_ != kProtocolDelta) return;
            readSnapshotAck(from, data);
            return;
        }
        default:
            ++stats_.unknown_packets;
            return;
    }
}

// --- 3.0: ajustes ------------------------------------------------------------------

void NetworkSession::configure(const NetSettings& settings) {
    // Con la partida abierta no cambia nada (el cliente ya tiene la precision
    // y el protocolo del servidor): vale para la siguiente.
    next_settings_ = settings;
    configured_ = true;
}

NetSettings NetworkSession::settings() const {
    if (role_ != NetRole::None) return settings_;
    return configured_ ? next_settings_ : NetSettings::fromCVars();
}

std::uint32_t NetworkSession::protocol() const {
    if (role_ != NetRole::None || protocol_override_ != 0) return protocol_;
    return settings().protocol();
}

void NetworkSession::applySettings() {
    stats_ = NetStats{};
    settings_ = configured_ ? next_settings_ : NetSettings::fromCVars();
    settings_.rotation_bits = std::clamp(settings_.rotation_bits, 6, 15);
    if (!(settings_.position_precision > 0.0) || !std::isfinite(settings_.position_precision)) settings_.position_precision = 0.001;
    // NaN (de C++ o de la consola): el de por defecto. std::clamp/std::max lo dejarian
    // pasar, y una prioridad NaN rompe el orden de replicate() (std::sort indefinido).
    const NetSettings defaults;
    const auto finite = [](float v, float fallback) { return std::isnan(v) ? fallback : v; };
    settings_.snapshot_rate = std::clamp(finite(settings_.snapshot_rate, defaults.snapshot_rate), 1.0f, 120.0f);
    settings_.bandwidth = std::max(finite(settings_.bandwidth, defaults.bandwidth), 0.0f);
    settings_.interest_radius = std::max(finite(settings_.interest_radius, defaults.interest_radius), 0.0f);
    settings_.priority_distance = std::max(finite(settings_.priority_distance, defaults.priority_distance), 0.1f);
    settings_.rpc_rate = std::max(finite(settings_.rpc_rate, defaults.rpc_rate), 0.0f);
    protocol_ = protocol_override_ != 0 ? protocol_override_ : settings_.protocol();
    impl_->snap_precision = settings_.position_precision;
    impl_->snap_bits = settings_.rotation_bits;
}

bool NetworkSession::supports(std::uint32_t player, std::uint32_t feature) const {
    if (legacy_) return false;
    if (protocol_ == kProtocolDelta && role_ != NetRole::None) return true;
    if (role_ == NetRole::Client) return player == kServerId && (server_features_ & feature) == feature;
    if (role_ == NetRole::Server) {
        if (player == kServerId) return true;
        const auto it = impl_->info.find(player);
        return it != impl_->info.end() && it->second.known && (it->second.features & feature) == feature;
    }
    return false;
}

std::size_t NetworkSession::snapshotObjects() const { return impl_->snap.size(); }

std::size_t NetworkSession::pendingResyncs() const { return impl_->resync.size(); }

void NetworkSession::setRpcPermission(const std::string& name, RpcPermission permission) {
    if (permission == RpcPermission::Owner) rpc_rules_.erase(name);
    else rpc_rules_[name] = permission;
}

RpcPermission NetworkSession::rpcPermission(const std::string& name) const {
    const auto it = rpc_rules_.find(name);
    return it != rpc_rules_.end() ? it->second : RpcPermission::Owner;
}

void NetworkSession::setPublicRpcs(std::uint32_t net_id, std::vector<std::string> names) {
    if (const auto it = objects_.find(net_id); it != objects_.end()) it->second.public_rpcs = std::move(names);
}

void NetworkSession::setPriority(std::uint32_t net_id, float priority) {
    if (const auto it = objects_.find(net_id); it != objects_.end()) {
        it->second.priority = std::isfinite(priority) ? std::clamp(priority, 0.0f, 1000.0f) : 1.0f;
    }
}

void NetworkSession::warn(std::string text) {
    NetEvent e;
    e.type = NetEvent::Type::Warning;
    e.text = std::move(text);
    events_.push_back(std::move(e));
}

// --- 3.0: envio a quien entiende lo nuevo -------------------------------------------

void NetworkSession::sendPacket(std::uint32_t to, const std::string& data, std::uint8_t channel, std::uint32_t flags) {
    const bool reliable = (flags & ENET_PACKET_FLAG_RELIABLE) != 0;
    // Con el simulador de red, como todo lo demas (retraso y perdida).
    if (g_sim_latency > 0 || g_sim_jitter > 0 || g_sim_loss > 0) {
        sendRaw(to, data, reliable);
        return;
    }
    ENetPeer* peer = nullptr;
    if (role_ == NetRole::Client) {
        peer = impl_->server;
    } else if (const auto it = impl_->peers.find(to); it != impl_->peers.end()) {
        peer = it->second;
    }
    if (peer == nullptr) return;
    // Un canal que el otro no abrio (no deberia pasar): el rapido o el fiable.
    if (channel >= peer->channelCount) channel = reliable ? kChannelReliable : kChannelFast;
    ENetPacket* packet = enet_packet_create(data.data(), data.size(), flags);
    if (enet_peer_send(peer, channel, packet) != 0) enet_packet_destroy(packet);
}

void NetworkSession::sendFeature(std::uint32_t to, std::uint32_t feature, const std::string& data, std::uint8_t channel,
                                 std::uint32_t flags, const std::string& fallback, bool fallback_reliable) {
    if (role_ == NetRole::Client) {
        if (supports(kServerId, feature)) sendPacket(kServerId, data, channel, flags);
        else if (!fallback.empty()) sendRaw(kServerId, fallback, fallback_reliable);
        return;
    }
    const auto it = impl_->info.find(to);
    if (it == impl_->info.end()) return;
    Impl::PeerInfo& peer_info = it->second;
    if (!peer_info.known) {
        // Aun sin su Hello (lo manda en cuanto le llega el Welcome). Lo no
        // fiable que tiene forma antigua sale ya asi (cualquiera la entiende);
        // lo demas (RPC) espera a saberlo.
        if ((flags & ENET_PACKET_FLAG_RELIABLE) == 0 && !fallback.empty()) {
            sendRaw(to, fallback, fallback_reliable);
        } else if (peer_info.waiting.size() < 4096) {
            peer_info.waiting.push_back(WaitingPacket{data, channel, flags, fallback, fallback_reliable, feature});
        }
        return;
    }
    if ((peer_info.features & feature) == feature) {
        sendPacket(to, data, channel, flags);
    } else if (!fallback.empty()) {
        sendRaw(to, fallback, fallback_reliable);
    } else if (impl_->warned.insert("rpc-legacy-" + std::to_string(to)).second) {
        warn("el jugador " + std::to_string(to) + " usa una version anterior del motor: no recibe RPC");
    }
}

// --- 3.0: mensajes con modo de envio -------------------------------------------------

namespace {

// kUser (lo de siempre) para quien no entiende los modos.
std::string legacyUser(std::uint32_t from, std::uint32_t target, const std::string& name, const NetValue& value) {
    std::string data;
    put8(data, kUser);
    put32(data, from);
    put32(data, target);
    putStr(data, name);
    encodeValue(data, value);
    return data;
}

std::string userEx(SendMode mode, std::uint32_t from, std::uint32_t target, std::uint16_t seq, const std::string& name,
                   const NetValue& value) {
    std::string data;
    put8(data, kUserEx);
    put8(data, static_cast<std::uint8_t>(mode));
    put32(data, from);
    put32(data, target);
    put16(data, seq);
    putStr(data, name);
    encodeValue(data, value);
    return data;
}

// Canal y flags de ENet de cada modo. Los no fiables van sin secuencia de
// ENet: la del canal es una para todos los nombres (un estado nuevo de "A"
// tiraria uno viejo de "B"); los secuenciados llevan la suya por nombre.
std::uint8_t modeChannel(SendMode mode) { return mode == SendMode::Reliable ? kChannelReliable : kChannelFast; }
std::uint32_t modeFlags(SendMode mode) {
    return mode == SendMode::Reliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNSEQUENCED;
}

}  // namespace

bool NetworkSession::freshSequence(std::uint32_t from, const std::string& name, std::uint16_t seq) {
    const auto key = std::make_pair(from, name);
    const auto it = impl_->recv_seq.find(key);
    if (it != impl_->recv_seq.end() && !newer16(seq, it->second)) return false;
    if (impl_->recv_seq.size() < 65536 || it != impl_->recv_seq.end()) impl_->recv_seq[key] = seq;
    return true;
}

void NetworkSession::send(const std::string& name, const NetValue& value, std::uint32_t target, SendMode mode) {
    if (mode == SendMode::Reliable) {
        send(name, value, target);  // lo de siempre (kUser)
        return;
    }
    if (!connected()) return;
    const std::uint16_t seq = ++impl_->send_seq[name];
    const std::string data = userEx(mode, local_id_, target, seq, name, value);
    // Sin los modos (servidor o jugador anterior): como sendFast.
    const std::string fallback = legacyUser(local_id_, target, name, value);
    if (role_ == NetRole::Client) {
        if (target != local_id_) sendFeature(kServerId, kFeatureSendModes, data, modeChannel(mode), modeFlags(mode), fallback, false);
        return;
    }
    if (target == kEveryone) {
        for (const auto& [id, peer] : impl_->peers) {
            (void)peer;
            sendFeature(id, kFeatureSendModes, data, modeChannel(mode), modeFlags(mode), fallback, false);
        }
    } else if (target != kServerId) {
        sendFeature(target, kFeatureSendModes, data, modeChannel(mode), modeFlags(mode), fallback, false);
    }
}

// Servidor: reenvia un mensaje con modo a su destino, con el mismo modo y secuencia.
void NetworkSession::relayUser(std::uint32_t from, std::uint32_t target, SendMode mode, std::uint16_t seq,
                               const std::string& name, const NetValue& value) {
    const std::string data = userEx(mode, from, target, seq, name, value);
    const std::string fallback = legacyUser(from, target, name, value);
    // A quien no entiende los modos: fiable si lo era, si no por el canal rapido.
    const bool fallback_reliable = mode == SendMode::Reliable;
    if (target == kEveryone) {
        for (const auto& [id, peer] : impl_->peers) {
            (void)peer;
            if (id == from) continue;
            sendFeature(id, kFeatureSendModes, data, modeChannel(mode), modeFlags(mode), fallback, fallback_reliable);
        }
    } else if (target != kServerId && target != from && impl_->peers.contains(target)) {
        sendFeature(target, kFeatureSendModes, data, modeChannel(mode), modeFlags(mode), fallback, fallback_reliable);
    }
}

// --- 3.0: RPC ---------------------------------------------------------------------------

namespace {

std::string rpcPacket(std::uint32_t from, std::uint32_t net_id, RpcTarget target, std::uint32_t client, const std::string& name,
                      const NetValue& args, bool reliable) {
    std::string data;
    put8(data, kRpc);
    put8(data, reliable ? kRpcReliable : 0);
    put32(data, from);
    put32(data, net_id);
    put8(data, static_cast<std::uint8_t>(target));
    put32(data, client);
    putStr(data, name);
    encodeValue(data, args);
    return data;
}

}  // namespace

void NetworkSession::deliverRpc(std::uint32_t from, std::uint32_t net_id, const std::string& name, const NetValue& args) {
    ++stats_.rpc_received;
    NetEvent e;
    e.type = NetEvent::Type::Rpc;
    e.net_id = net_id;
    e.peer = from;
    e.text = name;
    e.value = args;
    if (const NetObject* o = object(net_id)) e.owner = o->owner;
    events_.push_back(std::move(e));
}

// Servidor: un RPC (suyo o de `from`, ya validado) a donde va.
void NetworkSession::routeRpc(std::uint32_t from, std::uint32_t net_id, RpcTarget target, std::uint32_t client,
                              const std::string& packet_in, const std::string& name, const NetValue& args, bool reliable) {
    const std::string packet = packet_in.empty() ? rpcPacket(from, net_id, target, client, name, args, reliable) : packet_in;
    const std::uint8_t channel = reliable ? kChannelReliable : kChannelFast;
    const std::uint32_t flags = reliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNSEQUENCED;
    const auto to = [&](std::uint32_t player) {
        if (player == kServerId) {
            deliverRpc(from, net_id, name, args);
        } else if (impl_->peers.contains(player)) {
            sendFeature(player, kFeatureRpc, packet, channel, flags);
        }
    };
    const NetObject* o = object(net_id);
    const std::uint32_t owner = o != nullptr ? o->owner : kServerId;
    switch (target) {
        case RpcTarget::Server: to(kServerId); break;
        case RpcTarget::Owner: to(owner); break;
        case RpcTarget::Client: to(client); break;
        case RpcTarget::All:
        case RpcTarget::Others:
            // El servidor tambien (salvo que lo pidiera el y fuera para los otros).
            if (!(target == RpcTarget::Others && from == kServerId)) deliverRpc(from, net_id, name, args);
            for (const auto& [id, peer] : impl_->peers) {
                (void)peer;
                // Todos: tambien a quien lo pidio (solo se ejecuta si el servidor lo acepto).
                if (target == RpcTarget::All || id != from) to(id);
            }
            break;
    }
}

bool NetworkSession::rpc(std::uint32_t net_id, const std::string& name, RpcTarget target, std::uint32_t client,
                         const NetValue& args, bool reliable, std::string* error) {
    const auto fail = [&](const std::string& why) {
        if (error != nullptr) *error = why;
        return false;
    };
    if (!connected()) return fail("no hay partida en red");
    if (name.empty()) return fail("falta el nombre del RPC");
    const NetObject* o = object(net_id);
    if (o == nullptr) return fail("no es un objeto de red (" + std::to_string(net_id) + ")");
    if (static_cast<std::uint8_t>(target) > static_cast<std::uint8_t>(RpcTarget::Client)) return fail("destino no valido");
    if (target == RpcTarget::Client && client == 0) return fail("falta el id del cliente");
    const std::string packet = rpcPacket(local_id_, net_id, target, client, name, args, reliable);
    if (settings_.rpc_max_bytes > 0 && packet.size() > settings_.rpc_max_bytes + 32u) {
        return fail("demasiado grande (" + std::to_string(packet.size()) + " bytes; net.RpcMaxBytes " +
                    std::to_string(settings_.rpc_max_bytes) + ")");
    }
    if (role_ == NetRole::Server) {
        ++stats_.rpc_sent;
        routeRpc(local_id_, net_id, target, client, packet, name, args, reliable);
        return true;
    }
    // Cliente: si solo es para mi, aqui mismo; si no, al servidor, que valida
    // quien lo pide y lo reparte (con Todos tambien me vuelve a mi: asi, si lo
    // rechaza, no se ejecuta en ningun sitio).
    if (!supports(kServerId, kFeatureRpc)) {
        return fail("el servidor usa una version anterior del motor y no entiende RPC: actualizalo");
    }
    const bool mine_only = (target == RpcTarget::Owner && o->owner == local_id_) ||
                           (target == RpcTarget::Client && client == local_id_);
    ++stats_.rpc_sent;
    if (mine_only) {
        deliverRpc(local_id_, net_id, name, args);
        return true;
    }
    sendPacket(kServerId, packet, reliable ? kChannelReliable : kChannelFast,
               reliable ? ENET_PACKET_FLAG_RELIABLE : ENET_PACKET_FLAG_UNSEQUENCED);
    return true;
}


// --- 3.0: replicacion por deltas (protocolo 3) ---------------------------------------
//
// Instantanea (servidor -> cliente, canal 2, no fiable): kSnapshot, seq (u32),
// hora del servidor (f64: en float, con el servidor dias encendido, dos
// instantaneas seguidas tendrian la misma hora) y entradas en orden de prioridad:
//   id (varint), flags (u8: 1 delta, 2 posicion, 4 giro), [edad de la base (u8)],
//   [posicion: 3 varint zigzag, en pasos de la precision; absolutas o diferencia
//   con la base], [giro empaquetado: smallest three de N bits].
// Ack (cliente -> servidor): kSnapshotAck, ultima seq (u32), mascara (u32: bit
// i = recibida la ultima - 1 - i), cuantos objetos le faltan (varint) y sus ids
// (varint): de esos no tiene la base y el servidor los manda enteros.
// Un objeto se manda si su estado cuantizado no es el ultimo que el cliente
// confirmo (ni el que va en camino); si no se confirma a tiempo, se repite.

namespace {

constexpr std::uint8_t kEntryDelta = 1;
constexpr std::uint8_t kEntryPosition = 2;
constexpr std::uint8_t kEntryRotation = 4;

void putEntry(std::string& out, std::uint32_t net_id, const QState& state, const QState* base, std::uint32_t age, int bits) {
    putVarint(out, net_id);
    const bool moved = base == nullptr || !(state.p[0] == base->p[0] && state.p[1] == base->p[1] && state.p[2] == base->p[2]);
    const bool turned = base == nullptr || state.rot != base->rot;
    std::uint8_t flags = 0;
    if (base != nullptr) flags |= kEntryDelta;
    if (moved) flags |= kEntryPosition;
    if (turned) flags |= kEntryRotation;
    put8(out, flags);
    if (base != nullptr) put8(out, static_cast<std::uint8_t>(age));
    if (moved) {
        for (int i = 0; i < 3; ++i) putVarint(out, zigzag(base != nullptr ? state.p[i] - base->p[i] : state.p[i]));
    }
    if (turned) putRotation(out, state.rot, bits);
}

// Suma sin desbordar (un paquete roto no es comportamiento indefinido).
std::int64_t addWrap(std::int64_t a, std::int64_t b) {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
}

}  // namespace

void NetworkSession::replicate() {
    const double now = time();
    const bool first = impl_->last_replicate < 0.0;
    const double dt = first ? 0.0 : std::clamp(now - impl_->last_replicate, 0.0, 1.0);
    impl_->last_replicate = now;
    const double rate = static_cast<double>(std::max(settings_.snapshot_rate, 1.0f));
    const double interval = 1.0 / rate;
    const bool limited = settings_.bandwidth > 0.0f;
    const double per_snapshot = static_cast<double>(settings_.bandwidth) / rate;
    // Lo ahorrado no pasa de dos instantaneas (sin rafagas), y al menos cabe
    // un paquete pequeno (con un presupuesto minimo algo sale de vez en cuando).
    const double cap = std::max(per_snapshot * 2.0, 128.0);
    for (auto& [id, peer_info] : impl_->info) {
        Impl::Replica& rep = peer_info.rep;
        if (!limited) continue;
        if (rep.tokens < 0.0) rep.tokens = std::min(per_snapshot, cap);
        else rep.tokens = std::min(rep.tokens + dt * static_cast<double>(settings_.bandwidth), cap);
    }
    impl_->snapshot_clock += dt;
    if (!first && impl_->snapshot_clock < interval) return;
    impl_->snapshot_clock = std::min(std::max(impl_->snapshot_clock - interval, 0.0), interval);
    if (impl_->peers.empty() || objects_.empty()) return;

    const double precision = settings_.position_precision;
    const int bits = settings_.rotation_bits;
    // El estado cuantizado de cada objeto, una vez por instantanea (no una
    // por jugador: con 16 jugadores y miles de objetos se notaba).
    struct Quantized {
        std::uint32_t net_id = 0;
        const NetObject* object = nullptr;
        QState state;
    };
    std::vector<Quantized> quantized;
    quantized.reserve(objects_.size());
    for (const auto& [net_id, o] : objects_) quantized.push_back(Quantized{net_id, &o, quantize(o, precision, bits)});
    struct Candidate {
        std::uint32_t net_id = 0;
        QState state;
        const Impl::Baseline* base = nullptr;
        float priority = 0.0f;
    };
    std::vector<Candidate> list;
    for (auto& [peer_id, peer_info] : impl_->info) {
        const auto peer_it = impl_->peers.find(peer_id);
        if (peer_it == impl_->peers.end()) continue;
        Impl::Replica& rep = peer_info.rep;
        // Repetir lo no confirmado tras ~1,5 viajes de ida y vuelta (si se perdio).
        const double resend = std::clamp(static_cast<double>(peer_it->second->roundTripTime) * 0.0015 + 0.05, 0.1, 1.0);
        const auto focus = focus_.find(peer_id);
        list.clear();
        for (const Quantized& entry : quantized) {
            const std::uint32_t net_id = entry.net_id;
            const NetObject& o = *entry.object;
            if (o.owner == peer_id) continue;  // lo suyo lo mueve el
            double distance = -1.0;
            if (focus != focus_.end()) distance = distanceBetween(o.position, focus->second);
            // Una posicion NaN (un cliente puede mandarla de lo suyo): como sin
            // distancia. Una prioridad NaN haria que std::sort no tenga un orden
            // valido (comportamiento indefinido: con libstdc++, fuera del vector).
            if (std::isnan(distance)) distance = -1.0;
            // Interes: el radio del objeto (setRelevance) o el de la partida.
            const float radius = o.relevance > 0.0f ? o.relevance : settings_.interest_radius;
            if (radius > 0.0f && distance > static_cast<double>(radius)) {
                ++stats_.entries_out_of_interest;
                continue;
            }
            const QState& state = entry.state;
            const auto acked = rep.acked.find(net_id);
            const Impl::Baseline* base = acked != rep.acked.end() ? &acked->second : nullptr;
            if (base != nullptr && base->state == state) {
                // El cliente ya lo tiene (lo confirmo).
                ++stats_.entries_unchanged;
                rep.priority.erase(net_id);
                continue;
            }
            // Ya va en camino (y aun no toca repetirlo por si se perdio).
            if (const auto sent = rep.sent.find(net_id);
                sent != rep.sent.end() && sent->second.state == state && now - sent->second.time < resend) {
                rep.priority.erase(net_id);
                continue;
            }
            // Prioridad: la del objeto, menos cuanto mas lejos del jugador, y
            // acumulada mientras espera (lo que lleva rato sin ir acaba yendo).
            float weight = std::max(o.priority, 0.001f);
            if (distance >= 0.0) {
                weight *= static_cast<float>(1.0 / (1.0 + distance / static_cast<double>(settings_.priority_distance)));
            }
            float& accumulated = rep.priority[net_id];
            accumulated += std::max(weight, 1.0e-6f);
            list.push_back(Candidate{net_id, state, base, accumulated});
        }
        if (list.empty()) continue;
        std::sort(list.begin(), list.end(), [](const Candidate& a, const Candidate& b) {
            return a.priority != b.priority ? a.priority > b.priority : a.net_id < b.net_id;
        });
        double allowed = limited ? rep.tokens : 1.0e300;
        std::size_t index = 0;
        for (int packets = 0; index < list.size() && packets < kSnapshotMaxPackets; ++packets) {
            const std::uint32_t seq = rep.next_seq;
            std::string data;
            put8(data, kSnapshot);
            put32(data, seq);
            putD(data, now);
            std::vector<std::pair<std::uint32_t, QState>> written;
            bool out_of_budget = false;
            for (; index < list.size(); ++index) {
                const Candidate& c = list[index];
                const QState* base = c.base != nullptr ? &c.base->state : nullptr;
                std::uint32_t age = 0;
                if (base != nullptr) {
                    age = seq - c.base->seq;
                    if (age == 0 || age > kMaxBaseAge) base = nullptr;  // base demasiado vieja: entero
                }
                std::string entry;
                putEntry(entry, c.net_id, c.state, base, age, bits);
                if (data.size() + entry.size() > kSnapshotMaxBytes) break;  // al siguiente paquete
                if (static_cast<double>(data.size() + entry.size()) > allowed) {
                    out_of_budget = true;
                    break;
                }
                data += entry;
                written.emplace_back(c.net_id, c.state);
                if (base != nullptr) ++stats_.entries_delta;
                else ++stats_.entries_full;
                rep.priority.erase(c.net_id);
                rep.sent[c.net_id] = Impl::Sent{seq, c.state, now};
            }
            if (written.empty()) break;
            sendPacket(peer_id, data, kChannelSnapshot, ENET_PACKET_FLAG_UNSEQUENCED);
            allowed -= static_cast<double>(data.size());
            if (limited) rep.tokens -= static_cast<double>(data.size());
            ++stats_.snapshots_sent;
            stats_.snapshot_bytes += data.size();
            rep.pending.emplace_back(seq, std::move(written));
            ++rep.next_seq;
            if (out_of_budget) break;
        }
        stats_.entries_deferred += list.size() - index;
        // Las que ya no se pueden confirmar (fuera de la mascara del ack).
        while (rep.pending.size() > 64) rep.pending.pop_front();
    }
}

void NetworkSession::readSnapshotAck(std::uint32_t from, const std::string& data) {
    const auto it = impl_->info.find(from);
    if (it == impl_->info.end()) return;
    Impl::Replica& rep = it->second.rep;
    Reader r{data};
    r.u8();
    const std::uint32_t latest = r.u32();
    const std::uint32_t mask = r.u32();
    // No puede confirmar lo que aun no se mando.
    if (!r.ok || latest == 0 || latest >= rep.next_seq) return;
    ++stats_.acks_received;
    const auto received = [&](std::uint32_t seq) {
        if (seq == latest) return true;
        const std::uint32_t d = latest - seq;
        return d >= 1 && d <= 32 && (mask & (1u << (d - 1))) != 0;
    };
    for (auto p = rep.pending.begin(); p != rep.pending.end();) {
        if (received(p->first)) {
            for (const auto& [net_id, state] : p->second) {
                if (!objects_.contains(net_id)) continue;
                Impl::Baseline& b = rep.acked[net_id];
                if (b.seq == 0 || p->first > b.seq) {
                    b.seq = p->first;
                    b.state = state;
                }
            }
            p = rep.pending.erase(p);
        } else if (p->first < latest && latest - p->first > 32) {
            p = rep.pending.erase(p);  // ya no se confirmara: perdida
        } else {
            ++p;
        }
    }
    // Objetos de los que le falta la base: el siguiente, entero.
    std::size_t at = r.at;
    std::uint64_t count = 0;
    if (!getVarint(data, at, count)) return;
    for (std::uint64_t i = 0; i < count && i < 64; ++i) {
        std::uint64_t id = 0;
        if (!getVarint(data, at, id) || id > 0xFFFFFFFFu) return;
        const auto net_id = static_cast<std::uint32_t>(id);
        rep.acked.erase(net_id);
        rep.sent.erase(net_id);
        ++stats_.resyncs;
    }
}

void NetworkSession::readSnapshot(const std::string& data) {
    Reader r{data};
    r.u8();
    const std::uint32_t seq = r.u32();
    const double server_time = r.f64();
    if (!r.ok || seq == 0 || !std::isfinite(server_time)) return;
    ++stats_.snapshots_received;
    // Lo que se confirma en el siguiente ack.
    if (impl_->snap_latest == 0) {
        impl_->snap_latest = seq;
        impl_->snap_mask = 0;
    } else if (seq != impl_->snap_latest && seq - impl_->snap_latest < 0x80000000u) {
        const std::uint32_t k = seq - impl_->snap_latest;
        impl_->snap_mask = (k >= 32 ? 0u : impl_->snap_mask << k) | (k <= 32 ? 1u << (k - 1) : 0u);
        impl_->snap_latest = seq;
    } else if (seq != impl_->snap_latest) {
        const std::uint32_t d = impl_->snap_latest - seq;
        if (d >= 1 && d <= 32) impl_->snap_mask |= 1u << (d - 1);
    }
    impl_->ack_due = true;
    // De vez en cuando, fuera lo guardado de objetos que ya no existen (una
    // instantanea que llego despues de su despawn o del cambio de escena): si
    // no, `snap` crece sin fin en una partida larga con objetos que van y vienen.
    if (++impl_->snap_prune >= 256) {
        impl_->snap_prune = 0;
        const std::uint32_t latest = impl_->snap_latest;
        std::erase_if(impl_->snap, [&](const auto& entry) {
            if (objects_.contains(entry.first)) return false;
            if (entry.second.ring.empty()) return true;
            const std::uint32_t age = latest - entry.second.ring.back().first;
            return age < 0x80000000u && age > 1024u;  // un spawn que aun no llego tiene su instantanea reciente
        });
    }
    const double precision = impl_->snap_precision;
    const int bits = impl_->snap_bits;
    std::size_t at = r.at;
    while (at < data.size()) {
        std::uint64_t id = 0;
        if (!getVarint(data, at, id) || id > 0xFFFFFFFFu || at >= data.size()) return;
        const auto net_id = static_cast<std::uint32_t>(id);
        const auto flags = static_cast<std::uint8_t>(data[at++]);
        const bool delta = (flags & kEntryDelta) != 0;
        const bool has_position = (flags & kEntryPosition) != 0;
        const bool has_rotation = (flags & kEntryRotation) != 0;
        std::uint32_t base_seq = 0;
        if (delta) {
            if (at >= data.size()) return;
            const auto age = static_cast<std::uint8_t>(data[at++]);
            if (age == 0) return;
            base_seq = seq - age;
        } else if (!has_position || !has_rotation) {
            return;  // uno entero lo lleva todo
        }
        std::int64_t p[3] = {0, 0, 0};
        if (has_position) {
            for (std::int64_t& v : p) {
                std::uint64_t z = 0;
                if (!getVarint(data, at, z)) return;
                v = unzigzag(z);
            }
        }
        std::uint64_t rot = 0;
        if (has_rotation && !getRotation(data, at, bits, rot)) return;
        const bool exists = objects_.contains(net_id);
        auto found = impl_->snap.find(net_id);
        QState state;
        if (delta) {
            const std::pair<std::uint32_t, QState>* base = nullptr;
            if (found != impl_->snap.end()) {
                for (const auto& e : found->second.ring) {
                    if (e.first == base_seq) {
                        base = &e;
                        break;
                    }
                }
            }
            if (base == nullptr) {
                // Sin la base (se perdio o es vieja): que lo mande entero. De un
                // objeto que ya no esta (llega tarde, tras su despawn) no se pide
                // nada: el servidor nunca lo mandaria y se pediria en cada ack.
                ++stats_.entries_missing_base;
                if (exists && impl_->resync.size() < 4096 &&
                    std::find(impl_->resync.begin(), impl_->resync.end(), net_id) == impl_->resync.end()) {
                    impl_->resync.push_back(net_id);
                }
                continue;
            }
            state = base->second;
            if (has_position) {
                for (int i = 0; i < 3; ++i) state.p[i] = addWrap(state.p[i], p[i]);
            }
            if (has_rotation) state.rot = rot;
        } else {
            for (int i = 0; i < 3; ++i) state.p[i] = p[i];
            state.rot = rot;
            std::erase(impl_->resync, net_id);
        }
        if (found == impl_->snap.end()) {
            // Demasiados objetos que no existen (un servidor roto): no crecer sin fin.
            if (!exists && impl_->snap.size() > objects_.size() + 4096) continue;
            found = impl_->snap.emplace(net_id, Impl::SnapObject{}).first;
        }
        Impl::SnapObject& so = found->second;
        // Guardado por orden de seq (bases de lo que venga).
        auto pos = std::find_if(so.ring.begin(), so.ring.end(), [&](const auto& e) { return e.first >= seq; });
        if (pos != so.ring.end() && pos->first == seq) pos->second = state;
        else so.ring.insert(pos, {seq, state});
        if (so.ring.size() > kSnapshotRing) so.ring.erase(so.ring.begin());
        if (so.ring.back().first == seq) so.newest_time = server_time;
        // Se ve solo si es mas nuevo que lo que ya se mostro.
        if (so.applied != 0 && (seq == so.applied || seq - so.applied >= 0x80000000u)) continue;
        const auto obj = objects_.find(net_id);
        if (obj == objects_.end()) continue;           // aun sin su spawn: lo aplica el spawn
        if (obj->second.owner == local_id_) continue;  // lo mio lo muevo yo
        so.applied = seq;
        NetEvent e;
        e.type = NetEvent::Type::Transform;
        e.net_id = net_id;
        e.time = server_time;
        e.position = NetPosition{dequantizeCoord(state.p[0], precision), dequantizeCoord(state.p[1], precision),
                                 dequantizeCoord(state.p[2], precision)};
        e.rotation = unpackRotation(state.rot, bits);
        obj->second.position = e.position;
        obj->second.rotation = e.rotation;
        record(net_id, e.position, e.rotation);
        ++stats_.entries_applied;
        events_.push_back(std::move(e));
    }
}

void NetworkSession::sendSnapshotAck() {
    if (!impl_->ack_due || local_id_ == 0 || impl_->snap_latest == 0) return;
    impl_->ack_due = false;
    std::string data;
    put8(data, kSnapshotAck);
    put32(data, impl_->snap_latest);
    put32(data, impl_->snap_mask);
    const std::size_t count = std::min<std::size_t>(impl_->resync.size(), 64);
    putVarint(data, count);
    for (std::size_t i = 0; i < count; ++i) putVarint(data, impl_->resync[i]);
    sendPacket(kServerId, data, kChannelSnapshot, ENET_PACKET_FLAG_UNSEQUENCED);
}

}  // namespace cramion::net
