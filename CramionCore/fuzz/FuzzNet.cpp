// Fuzzing de los paquetes de red (net/Network.h): los valores de los
// mensajes (decodeValue, tablas anidadas), las posiciones absolutas y la
// sesion entera (NetworkSession::receiveForTest) haciendo de servidor y de
// cliente. Es lo que cualquier jugador puede mandar al servidor dedicado.
//
// Entrada: 1 byte de papel (par = servidor, impar = cliente; con el bit 2,
// protocolo 3: instantaneas por deltas) y despues paquetes [u16 largo][bytes]
// que llegan uno detras de otro (asi un Spawn puede crear el objeto que mueve
// el Transform siguiente). Tambien los paquetes de la 3.0: RPC, mensajes con
// modo (secuenciados), Hello, instantaneas y sus ack.

#include "FuzzCommon.h"

#include "CramionCore/net/Network.h"

#include <cstring>

using namespace cramion;

namespace {

void put16(std::string& out, std::uint16_t v) {
    out.push_back(static_cast<char>(v & 0xff));
    out.push_back(static_cast<char>(v >> 8));
}
void put32(std::string& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}
void putStr(std::string& out, const std::string& s) {
    put32(out, static_cast<std::uint32_t>(s.size()));
    out += s;
}
void addPacket(std::string& input, const std::string& packet) {
    put16(input, static_cast<std::uint16_t>(packet.size()));
    input += packet;
}
void put64(std::string& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}
void putD(std::string& out, double v) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    put64(out, bits);
}

}  // namespace

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
    const std::filesystem::path seeds = fuzz::seedsFolder(argc, argv);
    if (seeds.empty()) return 0;
    std::error_code e;
    std::filesystem::create_directories(seeds, e);
    // Cliente: bienvenida, alguien entra, aparece un objeto, se mueve, cambia
    // una variable, un mensaje con una tabla y una escena nueva.
    net::NetValue table;
    table.type = net::NetValue::Type::Table;
    table.entries.emplace_back(net::NetValue::str("vida"), net::NetValue::num(100.0));
    table.entries.emplace_back(net::NetValue::num(1.0), net::NetValue::vec3({1.0f, 2.0f, 3.0f}));
    std::string client(1, '\x01');
    {
        std::string p(1, '\x01');  // kWelcome
        put32(p, 7);
        put32(p, 1);
        put32(p, 1);
        put32(p, net::kProtocolVersion);
        addPacket(client, p);
    }
    {
        std::string p(1, '\x02');  // kJoin
        put32(p, 9);
        addPacket(client, p);
    }
    {
        std::string p(1, '\x05');  // kSpawn
        put32(p, 3);
        put32(p, 1);
        putStr(p, "Prefabs/Jugador.crprefab");
        net::encodePosition(p, net::NetPosition{10.0, 2.0, -5.0});
        for (int i = 0; i < 3; ++i) put32(p, 0);
        put32(p, 0x3f800000u);  // w = 1
        addPacket(client, p);
    }
    {
        std::string p(1, '\x04');  // kUser
        put32(p, 1);
        put32(p, 0xffffffffu);
        putStr(p, "danio");
        net::encodeValue(p, table);
        addPacket(client, p);
    }
    fuzz::writeFile(seeds / "cliente.bin", client);
    // Servidor: un cliente manda un mensaje y una variable.
    std::string server(1, '\x00');
    {
        std::string p(1, '\x04');
        put32(p, 5);
        put32(p, 1);
        putStr(p, "hola");
        net::encodeValue(p, net::NetValue::str("mundo"));
        addPacket(server, p);
    }
    fuzz::writeFile(seeds / "servidor.bin", server);
    // 3.0, servidor: Hello, un mensaje secuenciado y un RPC (al objeto 3).
    std::string server30(1, '\x00');
    {
        std::string p(1, '\x0e');  // kHello
        put32(p, net::kFeaturesAll);
        addPacket(server30, p);
    }
    {
        std::string p(1, '\x0d');  // kUserEx: modo, de, destino, secuencia, nombre, valor
        p.push_back('\x02');
        put32(p, 5);
        put32(p, 1);
        put16(p, 7);
        putStr(p, "estado");
        net::encodeValue(p, net::NetValue::num(3.0));
        addPacket(server30, p);
    }
    {
        std::string p(1, '\x0c');  // kRpc: flags, de, objeto, destino, cliente, nombre, argumentos
        p.push_back('\x01');
        put32(p, 5);
        put32(p, 3);
        p.push_back('\x00');
        put32(p, 0);
        putStr(p, "Usar");
        net::encodeValue(p, table);
        addPacket(server30, p);
    }
    fuzz::writeFile(seeds / "servidor_v3.bin", server30);
    // 3.0, cliente con protocolo 3: bienvenida con capacidades y cuantizacion,
    // un objeto, una instantanea entera y otra con delta, y un RPC.
    std::string client3(1, '\x03');
    {
        std::string p(1, '\x01');  // kWelcome
        put32(p, 7);
        put32(p, 1);
        put32(p, 1);
        put32(p, net::kProtocolDelta);
        put32(p, net::kFeaturesAll);
        putD(p, 0.001);
        p.push_back('\x0a');       // bits del giro
        put32(p, 0x41a00000u);     // 20 instantaneas/s
        addPacket(client3, p);
    }
    {
        std::string p(1, '\x05');  // kSpawn
        put32(p, 3);
        put32(p, 1);
        putStr(p, "Prefabs/Jugador.crprefab");
        net::encodePosition(p, net::NetPosition{10.0, 2.0, -5.0});
        for (int i = 0; i < 3; ++i) put32(p, 0);
        put32(p, 0x3f800000u);
        addPacket(client3, p);
    }
    const std::uint64_t rotation = net::packRotation(core::Quat{}, 10);
    {
        std::string p(1, '\x0f');  // kSnapshot: seq, hora, entradas
        put32(p, 1);
        put32(p, 0x3f800000u);
        net::putVarint(p, 3);
        p.push_back('\x06');  // posicion y giro, enteros
        for (int i = 0; i < 3; ++i) net::putVarint(p, net::zigzag(1000 * (i + 1)));
        for (int i = 0; i < 4; ++i) p.push_back(static_cast<char>((rotation >> (8 * i)) & 0xff));
        addPacket(client3, p);
    }
    {
        std::string p(1, '\x0f');
        put32(p, 2);
        put32(p, 0x3f900000u);
        net::putVarint(p, 3);
        p.push_back('\x03');  // delta de la posicion sobre la instantanea 1
        p.push_back('\x01');  // edad de la base
        for (int i = 0; i < 3; ++i) net::putVarint(p, net::zigzag(-5));
        addPacket(client3, p);
    }
    {
        std::string p(1, '\x0c');
        p.push_back('\x01');
        put32(p, 1);
        put32(p, 3);
        p.push_back('\x02');
        put32(p, 0);
        putStr(p, "Abrir");
        net::encodeValue(p, table);
        addPacket(client3, p);
    }
    fuzz::writeFile(seeds / "cliente_v3.bin", client3);
    std::string value;
    net::encodeValue(value, table);
    fuzz::writeFile(seeds / "valor.bin", std::string(1, '\x01') + value);
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string all(reinterpret_cast<const char*>(data), size);
    // Valores y posiciones sueltos desde cualquier punto.
    {
        std::size_t at = 0;
        net::NetValue v;
        while (at < all.size() && net::decodeValue(all, at, v)) {
            std::string again;
            net::encodeValue(again, v);
        }
        at = 0;
        net::NetPosition p;
        net::decodePosition(all, at, p);
    }
    if (size < 1) return 0;
    net::NetworkSession session;
    const net::NetRole role = (data[0] & 1) == 0 ? net::NetRole::Server : net::NetRole::Client;
    if ((data[0] & 2) != 0) session.overrideProtocol(net::kProtocolDelta);  // instantaneas por deltas
    std::size_t at = 1;
    int packets = 0;
    while (at + 2 <= size && packets++ < 64) {
        const std::size_t n = static_cast<std::size_t>(data[at]) | (static_cast<std::size_t>(data[at + 1]) << 8);
        at += 2;
        const std::size_t take = std::min(n, size - at);
        session.receiveForTest(role, 2, all.substr(at, take));
        at += take;
    }
    session.takeEvents();
    return 0;
}
