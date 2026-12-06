// Prueba de consola del codigo C++ de los paquetes (PackageCode.h, ROADMAP
// 3.5): que archivos son codigo, autores de confianza, la decision (preguntar,
// permitir, bloquear; el MCP sin allow_cpp bloquea) y que el sistema de
// scripts de C++ no compila la carpeta de un paquete bloqueado.

#include "PackageCode.h"

#include "CramionCore/scripting/CppScripts.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace cramion;
using namespace cramion::editor;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    std::printf("  %s %s\n", ok ? "OK   " : "FALLO", what.c_str());
    if (!ok) ++failures;
}

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string readAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool contains(const std::vector<fs::path>& list, const fs::path& file) {
    return std::find(list.begin(), list.end(), file) != list.end();
}

}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "cramion package code tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);

    std::printf("Archivos de codigo\n");
    check(packagecode::isCodeFile("Scripts/Jugador.cpp") && packagecode::isCodeFile("a/B.H") &&
              packagecode::isCodeFile("x.hpp") && packagecode::isCodeFile("x.inl") && packagecode::isCodeFile("x.cc"),
          ".cpp, .H (mayusculas), .hpp, .inl y .cc son codigo");
    check(!packagecode::isCodeFile("Rocas/roca.png") && !packagecode::isCodeFile("x.crshader") &&
              !packagecode::isCodeFile("x.cs") && !packagecode::isCodeFile("cpp") && !packagecode::isCodeFile(".cramion-codigo-bloqueado"),
          "imagenes, shaders, C# y la marca no lo son");
    const fs::path pkg = root / "pkg";
    write(pkg / "Rocas" / "roca.png", "png");
    write(pkg / "Scripts" / "Roca.cpp", "// codigo");
    write(pkg / "Scripts" / "Roca.h", "// codigo");
    write(pkg / "Scripts" / "detalle" / "util.hpp", "// codigo");
    write(pkg / "LEEME.md", "texto");
    const std::vector<std::string> files = packagecode::codeFilesIn(pkg);
    check(files == std::vector<std::string>{"Scripts/Roca.cpp", "Scripts/Roca.h", "Scripts/detalle/util.hpp"},
          "lista los 3 archivos de codigo, relativos y ordenados");
    check(packagecode::codeFilesIn(root / "no existe").empty(), "carpeta que no existe: sin codigo");

    std::printf("Autores de confianza\n");
    const std::string bob = packagecode::trustKey("https://cramion.mantraxtools.store/api/", "bob", 7);
    check(bob == "https://cramion.mantraxtools.store/api#bob#7", "clave servidor#usuario#id (sin la barra final)");
    check(packagecode::trustKey("https://x/api", "bob") == "https://x/api#bob", "sin id (un servidor que no lo da): servidor#usuario");
    check(packagecode::trustKey("https://x/api", "").empty() && packagecode::trustKey("", "bob").empty(),
          "sin usuario de la Store (un .crwpack del disco): sin clave");
    const fs::path trust_file = root / "Settings" / "PackageTrust.json";
    check(packagecode::loadTrust(trust_file).authors.empty(), "sin archivo: nadie de confianza");
    packagecode::TrustList trust;
    trust.authors.insert(bob);
    check(packagecode::saveTrust(trust_file, trust) && packagecode::loadTrust(trust_file).authors == trust.authors,
          "la lista se guarda y se lee");
    write(trust_file.parent_path() / "roto.json", "{no es json");
    check(packagecode::loadTrust(trust_file.parent_path() / "roto.json").authors.empty(), "archivo roto: nadie de confianza");

    std::printf("Decision\n");
    using packagecode::Decision;
    using packagecode::Policy;
    const std::string alice = packagecode::trustKey("https://cramion.mantraxtools.store/api", "alice", 8);
    check(packagecode::decide({}, alice, trust, Policy::Ask) == Decision::NoCode, "sin codigo: se instala sin preguntar");
    check(packagecode::decide(files, alice, trust, Policy::Ask) == Decision::Ask, "con codigo de alguien desconocido: pregunta");
    check(packagecode::decide(files, bob, trust, Policy::Ask) == Decision::Allow, "autor de confianza: no pregunta");
    check(packagecode::decide(files, packagecode::trustKey("https://cramion.mantraxtools.store/api", "bob", 31), trust,
                              Policy::Ask) == Decision::Ask,
          "otra cuenta con el nombre de uno de confianza (borrada y vuelta a registrar): pregunta");
    check(packagecode::decide(files, "", trust, Policy::Ask) == Decision::Ask, "un .crwpack del disco (sin autor verificado): pregunta");
    packagecode::TrustList empty_key;
    empty_key.authors.insert("");
    check(packagecode::decide(files, "", empty_key, Policy::Ask) == Decision::Ask, "una clave vacia en la lista no vale");
    check(packagecode::decide(files, alice, trust, Policy::Allow) == Decision::Allow, "MCP con allow_cpp=true: se permite");
    check(packagecode::decide(files, bob, trust, Policy::Block) == Decision::Block,
          "MCP sin allow_cpp: se bloquea (aunque el autor sea de confianza)");

    std::printf("Marca de bloqueo y scripts de C++\n");
    const fs::path assets = root / "Assets";
    write(assets / "Scripts" / "Mio.cpp", "// del usuario");
    const fs::path installed = assets / "Packages" / "com.bob.rocas";
    fs::create_directories(installed.parent_path(), ec);  // copy solo crea la ultima carpeta
    fs::copy(pkg, installed, fs::copy_options::recursive, ec);
    check(!ec && packagecode::codeFilesIn(installed).size() == 3, "paquete copiado a Assets/Packages/com.bob.rocas");
    scripting::CppScriptSystem cpp;
    cpp.setAssetsRoot(assets);
    check(contains(cpp.sources(), assets / "Scripts" / "Mio.cpp") && contains(cpp.sources(), installed / "Scripts" / "Roca.cpp"),
          "sin marca: el codigo del paquete se compila con el del usuario");
    std::string error;
    check(!packagecode::isBlocked(installed) && packagecode::setBlocked(installed, true, files, &error) &&
              packagecode::isBlocked(installed),
          "se pone la marca " + std::string(scripting::kCppBlockedMarker));
    check(readAll(installed / scripting::kCppBlockedMarker).find("Scripts/detalle/util.hpp") != std::string::npos,
          "la marca lista los archivos bloqueados");
    const std::vector<fs::path> blocked_sources = cpp.sources();
    check(contains(blocked_sources, assets / "Scripts" / "Mio.cpp") && !contains(blocked_sources, installed / "Scripts" / "Roca.cpp") &&
              blocked_sources.size() == 1,
          "con la marca: solo se compila el del usuario (ni el .cpp del paquete ni sus subcarpetas)");
    check(packagecode::codeFilesIn(installed).size() == 3, "la marca no cuenta como codigo");
    {
        // Otro paquete cuyo nombre empieza igual (com.bob.rocas2): la marca de
        // com.bob.rocas no lo bloquea (se compara por carpetas, no por texto).
        const fs::path sibling = assets / "Packages" / "com.bob.rocas2";
        write(sibling / "Otra.cpp", "// codigo");
        const std::vector<fs::path> with_sibling = cpp.sources();
        check(contains(with_sibling, sibling / "Otra.cpp") && !contains(with_sibling, installed / "Scripts" / "Roca.cpp"),
              "un paquete con un nombre que empieza igual no queda bloqueado");
        fs::remove_all(sibling, ec);
    }
    {
        // La marca como carpeta (su nombre empieza por punto, como las ocultas
        // que se saltan) tambien bloquea: lo mismo que dice isBlocked.
        const fs::path other = assets / "Packages" / "com.bob.carpeta";
        write(other / "Scripts" / "Dentro.cpp", "// codigo");
        fs::create_directories(other / scripting::kCppBlockedMarker, ec);
        const std::vector<fs::path> with_folder = cpp.sources();
        check(packagecode::isBlocked(other) && !contains(with_folder, other / "Scripts" / "Dentro.cpp") &&
                  contains(with_folder, assets / "Scripts" / "Mio.cpp"),
              "la marca como carpeta tambien bloquea (como la ve el Package Manager)");
        fs::remove_all(other, ec);
    }
    check(packagecode::setBlocked(installed, false, {}, &error) && !packagecode::isBlocked(installed) &&
              contains(cpp.sources(), installed / "Scripts" / "Roca.cpp"),
          "al permitirlo se quita la marca y vuelve a compilarse");
    check(packagecode::setBlocked(installed, false, {}, &error), "quitar una marca que no esta: no es un error");
    {
        // Al permitirlo, la fecha de ahora: la DLL puede ser mas nueva que el paquete.
        const fs::path roca = installed / "Scripts" / "Roca.cpp";
        fs::last_write_time(roca, fs::file_time_type::clock::now() - std::chrono::hours(48), ec);
        const auto before = fs::last_write_time(roca, ec);
        packagecode::touch(installed, {"Scripts/Roca.cpp", "no/existe.cpp"});
        check(fs::last_write_time(roca, ec) > before + std::chrono::hours(47), "touch pone la fecha de ahora (y salta lo que no existe)");
    }

    fs::remove_all(root, ec);
    std::printf(failures == 0 ? "TODO OK\n" : "%d FALLO(S)\n", failures);
    return failures == 0 ? 0 : 1;
}
