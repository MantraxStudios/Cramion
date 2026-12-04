#pragma once

// Cierres del servidor dedicado (CramionServer), como los del editor y el
// reproductor (LoadingScreen.h) pero sin ventana: nadie esta delante para
// cerrar un cuadro de error, y un servidor que se cae tiene que terminar ya
// (para que lo reinicie su servicio).
//
//   Windows: SEH (acceso no valido, pila desbordada...), std::terminate,
//            abort(), virtual pura y parametro no valido de la CRT. Minidump
//            (.dmp, se abre con Visual Studio / WinDbg) y un informe (.txt) con
//            la pila, el contexto (proyecto, escena, puerto, jugadores...), la
//            memoria y las ultimas lineas de la consola.
//   Linux:   senales SIGSEGV/SIGABRT/SIGFPE/SIGILL/SIGBUS (pila de
//            backtrace(), sin minidump) y std::terminate. Despues, la senal
//            sigue a la del sistema (volcado de memoria si esta activado).
//
// Los informes van a la carpeta de datos del servidor:
// %LOCALAPPDATA%/Cramion/Servers/Crashes (Linux: ~/.local/share/Cramion/...),
// con el nombre <aplicacion>_<fecha>.txt, y una marca <aplicacion>.pending que
// el siguiente arranque dice en la consola.

#include <filesystem>
#include <string>

namespace cramion::server {

// Instala los manejadores (al principio de main). `folder` se crea si no existe.
void installServerCrashHandler(const std::filesystem::path& folder, const std::string& app_name);

// Un dato del contexto que sale en el informe ("Proyecto", "Escena"...).
void setServerCrashContext(const std::string& key, const std::string& value);

// Una linea para "Ultimas lineas del registro" (las de std::cout y std::cerr
// ya se guardan solas tras installServerCrashHandler).
void serverCrashBreadcrumb(const std::string& line);

// Informe del ultimo cierre por error (y borra la marca); vacio si no hubo.
std::filesystem::path takePendingServerCrash(const std::filesystem::path& folder, const std::string& app_name);

// Pruebas (--crash-test <tipo>): 0 acceso no valido, 1 abort(), 2 excepcion
// de C++ sin capturar, 3 std::terminate.
[[noreturn]] void serverTestCrash(int kind);

}  // namespace cramion::server
