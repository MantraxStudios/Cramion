#ifndef CRAMION_CORE_CPP_SCRIPT_IPC_H
#define CRAMION_CORE_CPP_SCRIPT_IPC_H

// Canal entre el motor y CramionScriptHost.exe (el proceso aparte donde corre
// la DLL de los scripts de C++): un bloque de memoria compartida y dos eventos
// de Windows. Va por turnos: quien escribe pone `turn` al otro lado y lo
// despierta. Los mensajes son los de cramion/CppProtocol.h.
//
// Motor -> proceso: Load, Create, Destroy, Call, CallMany, Quit. El proceso
// contesta Done; mientras ejecuta un script, sus llamadas al motor van como
// Rpc y el motor contesta RpcReply.
//
// CallMany junta los eventos de una fase (fixedUpdate de todos los pasos,
// colisiones, start + update + lateUpdate) en un solo viaje: con 500 scripts,
// un cambio de contexto por fase en vez de 1500 por frame. El proceso apunta
// en `progress` la llamada en curso: el tiempo maximo cuenta por llamada (no
// por lote) y, si el proceso cae o se corta, el motor sabe de que script era.
//
// Si el proceso muere (fallo de un script que no se pudo atrapar), antes deja
// en `crash` lo que paso; el motor lo lee, desactiva el script y lo reinicia.

#include <atomic>
#include <cstdint>
#include <string>

namespace cramion::cppipc {

constexpr std::uint32_t kDataSize = 4u << 20;  // 4 MB por mensaje

enum class Op : std::uint32_t {
    // str ruta de la DLL, u32 sesion -> Done: u32 estado, str error, u32 n, str clase x n, u32 n, u32 eventos x n.
    // Eventos: los que sobrescribe cada clase (bit 1 << cppproto::Event); el motor no envia los demas.
    // Un proceso anterior no los manda (el motor da todos) y un motor anterior no los lee.
    Load = 1,
    Create = 2,   // u32 id, str clase, u64 entidad, u32 n, (str clave, str valor) x n -> Done
    Destroy = 3,  // u32 id -> Done
    Call = 4,     // u32 id, u32 evento, EventArgs -> Done
    Quit = 5,
    Describe = 6,  // -> Done: str JSON con las clases, su archivo y sus propiedades
    Callback = 7,  // u64 id, str JSON con los argumentos -> Done (un callback que el script dio a la API)
    Message = 8,   // u32 id, str metodo, str JSON del valor -> Done (botones de UI: on_click "OnJugar"...)
    Snapshot = 9,  // u32 id -> Done: str JSON {"props":{...},"state":...} (recarga en caliente)
    Restore = 10,  // u32 id, str JSON de Snapshot -> Done (propiedades + onAfterReload(state))
    // u32 n, (u32 id, u32 evento, EventArgs) x n -> Done: u32 fallos, (u32 indice, u32 Status, str error
    // [, u32 id de la duena si Status = CrashOwner]) x fallos.
    // Tras fallar, las demas llamadas de esa instancia en el lote se saltan; un id que ya no existe, tambien.
    CallMany = 11,
    // Inspector en vivo (3.1): u32 id, str JSON {"nombre": valor} con lo que se cambia ("" = nada) -> Done:
    // str JSON con todos sus Property<T> como estan ahora (sin llamar a onBeforeReload ni a nada del script).
    // Una DLL sin cramion_properties (SDK anterior) o un proceso anterior contestan Missing.
    Properties = 12,
    Rpc = 100,       // proceso -> motor: u32 rpc, datos
    RpcReply = 101,  // motor -> proceso: la respuesta
    Done = 200,      // proceso -> motor: u32 estado, str error
};

enum class Status : std::uint32_t {
    Ok = 0,
    Exception = 1,  // excepcion de C++ (std::exception o lo que sea)
    Crash = 2,      // fallo de hardware atrapado (acceso invalido, division por 0, pila llena...)
    Missing = 3,    // no hay esa clase / instancia, o la DLL no carga
    // Fallo de hardware dentro de una corrutina o un invoke: la culpa es de su
    // duena (no de la que recibio el evento Time). Tras el texto va su id (u32).
    // En respuesta a Call, CallMany, Callback y Message.
    CrashOwner = 4,
};

struct Block {
    std::atomic<std::uint32_t> turn;  // 0 nadie, 1 le toca al proceso, 2 le toca al motor
    std::uint32_t op;
    std::uint32_t size;
    std::uint32_t host_ready;  // el proceso arranco y escucha
    // CallMany: 1 + el indice de la llamada en curso (0 = ninguna). Lo pone a 0
    // el motor al enviar; lo escribe el proceso antes de cada llamada.
    std::atomic<std::uint32_t> progress;
    char crash[4096];          // lo ultimo que paso antes de morir (texto)
    std::uint8_t data[kDataSize];
};

inline std::string blockName(std::uint32_t engine_pid, std::uint32_t serial) {
    return "Local\\CramionScripts_" + std::to_string(engine_pid) + "_" + std::to_string(serial);
}

}  // namespace cramion::cppipc

#endif  // CRAMION_CORE_CPP_SCRIPT_IPC_H
