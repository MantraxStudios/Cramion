#ifndef CRAMION_EDITOR_PACKAGE_CODE_H
#define CRAMION_EDITOR_PACKAGE_CODE_H

// Codigo C++ en los paquetes de la Cramion Store (ROADMAP 3.5).
//
// Un paquete puede traer scripts de C++ (.cpp, .h...): compilados, se ejecutan
// con los permisos del usuario dentro del editor y del juego (pueden leer y
// borrar archivos, conectarse a internet...). Por eso el codigo de un paquete
// nunca se compila sin permiso:
//
//   - Antes de copiarlo a Assets/Packages/<nombre>, el Package Manager lista
//     sus archivos de codigo y pregunta: "Instalar y permitir el codigo",
//     "Instalar sin el codigo" o "Cancelar". Con los de la Store se puede
//     "Confiar en este autor" (su cuenta de la Store): sus paquetes ya no
//     preguntan (PackageTrust.json en %LOCALAPPDATA%/Cramion/Settings).
//   - Sin permiso, la carpeta del paquete lleva el archivo
//     scripting::kCppBlockedMarker y el sistema de scripts de C++ no compila
//     nada de ella (ni en el editor ni al exportar). La ficha del paquete
//     deja permitirlo despues ("Permitir el codigo...").
//   - Por MCP no se pregunta: package_install con allow_cpp=true lo permite;
//     sin el, el paquete se instala con el codigo bloqueado.
//
// Esta parte no usa ImGui: la prueba CramionPackageCodeTests.

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace cramion::editor::packagecode {

// .cpp .cc .cxx .c .h .hpp .hh .hxx .inl .ipp... (lo que el compilador de los
// scripts compila o incluye).
bool isCodeFile(const std::filesystem::path& file);
// Los archivos de codigo de una carpeta (recursivo): rutas relativas con '/',
// ordenadas. Sin la marca de bloqueo (no es codigo).
std::vector<std::string> codeFilesIn(const std::filesystem::path& folder);

// Autores de confianza: claves "<servidor>#<usuario>#<id>" (la cuenta de la
// Store que publico el paquete, no el "author" del manifiesto, que lo escribe
// cualquiera). El id (el numero de la cuenta) va porque un nombre se puede
// volver a registrar si se borra la cuenta: el nuevo dueno del nombre no
// hereda la confianza. Sin id (un servidor que no lo da): "<servidor>#<usuario>".
// Un .crwpack del disco no tiene autor verificado: siempre pregunta.
struct TrustList {
    std::set<std::string> authors;
};
std::string trustKey(const std::string& registry, const std::string& store_user, std::uint64_t store_user_id = 0);
TrustList loadTrust(const std::filesystem::path& file);
bool saveTrust(const std::filesystem::path& file, const TrustList& trust);

// Quien decide: la ventana pregunta; el MCP permite (allow_cpp) o bloquea.
enum class Policy : int { Ask = 0, Allow = 1, Block = 2 };
enum class Decision {
    NoCode,  // sin codigo: se instala sin preguntar
    Allow,   // se instala y el codigo se compila
    Block,   // se instala con el codigo bloqueado
    Ask,     // hay que preguntar al usuario antes de copiar nada
};
// `trust_key` vacio = sin autor verificado (no vale la lista de confianza).
Decision decide(const std::vector<std::string>& code_files, const std::string& trust_key, const TrustList& trust,
                Policy policy);

// La marca en la carpeta del paquete (Assets/Packages/<nombre>).
bool isBlocked(const std::filesystem::path& package_folder);
// Pone (con la lista de archivos, para quien la abra) o quita la marca.
bool setBlocked(const std::filesystem::path& package_folder, bool blocked, const std::vector<std::string>& code_files,
                std::string* error = nullptr);
// Pone la fecha de ahora a esos archivos: el sistema de scripts compila por
// fechas y los de un paquete pueden ser mas viejos que la DLL (al permitirlo,
// tiene que compilarse con ellos).
void touch(const std::filesystem::path& package_folder, const std::vector<std::string>& code_files);

}  // namespace cramion::editor::packagecode

#endif  // CRAMION_EDITOR_PACKAGE_CODE_H
