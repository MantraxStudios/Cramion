// Medidas de la compilacion de los scripts de C++ (Cramion 3.1, CppBuild.h).
//
//   cramion_cppbuild_bench <Assets> <sdk> <trabajo> [--jobs N] [--niveles 0,1,2]
//       [--antes] [--sin-pch] [--lineas] [--fuente Scripts/X.cpp] [--cabecera Scripts/Y.h] [--json salida.json]
//       [--compilador <clang++.exe, cl.exe, vcvars64.bat o g++>]
//
// Copia <Assets> y <sdk> a <trabajo> (las fuentes originales no se tocan: los
// escenarios cambian la copia) y, con el compilador de los scripts (el
// incluido, toolchain/ junto a este ejecutable, o --compilador), mide
// por cada nivel -O:
//   frio          sin objetos (la primera vez, o tras cambiar el compilador o los flags)
//   sin cambios   otra vez igual (reutiliza la DLL)
//   tocar         la fecha de todas las fuentes cambia, el contenido no
//   un .cpp       un comentario al final de --fuente
//   una cabecera  un comentario al final de --cabecera (recompila los .cpp que la incluyen)
// Con --antes, tambien la compilacion de antes de la 3.1 (todo en un proceso, -O2).
// Con --lineas, -O1 y -O2 con la depuracion solo de lineas, como el editor (sin
// --lineas, completa: como el juego exportado y el modo Depurar).
// Las DLL quedan en <trabajo>/out/<nivel>/ para comparar sus exportaciones.

#include "CramionCore/scripting/CppBuild.h"
#include "CramionCore/scripting/CppScripts.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace cramion::scripting;
using nlohmann::json;

namespace {

std::vector<fs::path> collect(const fs::path& root, bool headers) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::string ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".cpp" || (headers && (ext == ".h" || ext == ".hpp"))) out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

void appendComment(const fs::path& file, int n) {
    std::ofstream(file, std::ios::binary | std::ios::app) << "\n// cramion_cppbuild_bench " << n << "\n";
}

void touchAll(const fs::path& root) {
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    for (const fs::path& f : collect(root, true)) fs::last_write_time(f, now, ec);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "uso: cramion_cppbuild_bench <Assets> <sdk> <trabajo> [--jobs N] [--niveles 0,1,2] [--antes] [--sin-pch] [--lineas]\n"
                     "       [--fuente Scripts/X.cpp] [--cabecera Scripts/Y.h] [--json salida.json]\n"
                     "       [--compilador <clang++.exe, cl.exe, vcvars64.bat o g++>]\n";
        return 2;
    }
    const fs::path assets_src = argv[1];
    const fs::path sdk_src = argv[2];
    const fs::path work = argv[3];
    int jobs = 0;
    std::vector<int> levels{0, 1, 2};
    bool before = false;
    bool pch = true;
    bool lines = false;
    std::string source_rel = "Scripts/Crafteo.cpp";
    std::string header_rel = "Scripts/Inventario.h";
    fs::path json_out;
    std::string compiler_arg;
    for (int i = 4; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--jobs") jobs = std::atoi(next().c_str());
        else if (a == "--niveles") {
            levels.clear();
            for (const char c : next()) {
                if (c >= '0' && c <= '2') levels.push_back(c - '0');
            }
        } else if (a == "--antes") before = true;
        else if (a == "--sin-pch") pch = false;
        else if (a == "--lineas") lines = true;
        else if (a == "--fuente") source_rel = next();
        else if (a == "--cabecera") header_rel = next();
        else if (a == "--json") json_out = next();
        else if (a == "--compilador") compiler_arg = next();
    }

    // Copia de trabajo.
    std::error_code ec;
    const fs::path assets = work / "Assets";
    const fs::path sdk = work / "sdk";
    fs::remove_all(assets, ec);
    fs::remove_all(sdk, ec);
    fs::create_directories(work, ec);
    fs::copy(assets_src, assets, fs::copy_options::recursive, ec);
    if (ec) {
        std::cerr << "no se pudo copiar " << assets_src.string() << ": " << ec.message() << "\n";
        return 1;
    }
    fs::copy(sdk_src, sdk, fs::copy_options::recursive, ec);
    if (ec) {
        std::cerr << "no se pudo copiar " << sdk_src.string() << ": " << ec.message() << "\n";
        return 1;
    }
    std::string kind;
    std::string compiler = CppScriptSystem::findCompiler(&kind);
    if (!compiler_arg.empty()) {
        // Otro compilador (para probar MSVC, el clang del sistema o g++), como lo elige el editor.
        std::string l = compiler_arg;
        std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const bool bat = l.size() > 4 && l.substr(l.size() - 4) == ".bat";
        const bool clang = l.find("clang") != std::string::npos;
        kind = bat || (l.find("cl.exe") != std::string::npos && !clang) ? "MSVC" : l.find("g++") != std::string::npos && !clang ? "g++" : "clang++";
        compiler = compiler_arg;
    }
    if (compiler.empty()) {
        std::cerr << "no hay compilador de C++ (toolchain/ junto al ejecutable o script.cpp.Compiler)\n";
        return 1;
    }
    std::cout << "compilador: " << kind << " (" << compiler << ")\n";

    cppbuild::Request base;
    base.compiler = compiler;
    base.kind = kind;
    base.assets_root = assets;
    base.sdk_folder = sdk;
    base.obj_root = work / "obj";
    base.jobs = jobs;
    base.pch = pch;
    const auto refresh = [&](cppbuild::Request& r) {
        r.sources = collect(assets, false);
        r.headers.clear();
        for (const fs::path& f : collect(assets, true)) {
            if (f.extension() != ".cpp") r.headers.push_back(f);
        }
    };

    json results = json::array();
    int stamp = 0;
    const auto run = [&](const std::string& label, int level, cppbuild::Request r) {
        refresh(r);
        r.optimization = level;
        r.line_tables_only = lines && level > 0 && r.incremental;
        const fs::path folder = work / "out" / (r.incremental ? "O" + std::to_string(level) + (r.line_tables_only ? "gl" : "") : std::string("antes"));
        fs::create_directories(folder, ec);
        r.output = folder / ("scripts_" + std::to_string(++stamp) + ".dll");
        const cppbuild::Result res = cppbuild::build(r);
        double peak = 0.0;
        for (const cppbuild::FileReport& f : res.files) peak = std::max(peak, f.peak_mb);
        std::printf("%-6s %-14s %8.1f s  compilados %3d  reutilizados %3d  compilar %7.1f s  enlazar %5.1f s  cpu %7.1f s  pch %s  "
                    "procesos %d  memoria max %5.0f MB  %s\n",
                    r.incremental ? ("-O" + std::to_string(level) + (r.line_tables_only ? "gl" : "")).c_str() : "antes", label.c_str(), res.total_seconds, res.compiled,
                    res.reused, res.compile_seconds, res.link_seconds, res.cpu_seconds, res.pch_built ? "creada" : (res.pch_used > 0 ? "usada" : "no"),
                    res.jobs, peak, res.ok ? (res.linked ? "enlazada" : "DLL reutilizada") : "FALLO");
        std::fflush(stdout);
        if (!res.ok) std::cout << res.log.substr(0, 3000) << "\n";
        json files = json::array();
        for (const cppbuild::FileReport& f : res.files) {
            if (f.reused) continue;
            files.push_back(json{{"source", fs::path(f.source).filename().string()}, {"seconds", f.seconds}, {"cpu", f.cpu_seconds},
                                 {"peak_mb", f.peak_mb}, {"pch", f.pch}, {"ok", f.ok}});
        }
        results.push_back(json{{"scenario", label}, {"level", level}, {"incremental", r.incremental}, {"lines", r.line_tables_only}, {"ok", res.ok},
                               {"linked", res.linked}, {"total", res.total_seconds}, {"prepare", res.prepare_seconds},
                               {"compile", res.compile_seconds}, {"link", res.link_seconds}, {"cpu", res.cpu_seconds},
                               {"compiled", res.compiled}, {"reused", res.reused}, {"jobs", res.jobs}, {"pch_built", res.pch_built},
                               {"pch_used", res.pch_used}, {"peak_mb", peak}, {"output", res.output.generic_string()},
                               {"config", res.config}, {"files", files}});
        if (!json_out.empty()) std::ofstream(json_out, std::ios::binary | std::ios::trunc) << results.dump(1);
        return res.ok;
    };

    if (before) {
        cppbuild::Request r = base;
        r.incremental = false;
        run("frio", 2, r);
    }
    for (const int level : levels) {
        // Sin objetos de este nivel (frio de verdad).
        for (fs::directory_iterator it(base.obj_root, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path().filename().string().find("-O" + std::to_string(level) + " ") != std::string::npos) fs::remove_all(it->path(), ec);
        }
        cppbuild::Request r = base;
        if (!run("frio", level, r)) continue;
        run("sin cambios", level, r);
        touchAll(assets);
        run("tocar", level, r);
        appendComment(assets / source_rel, ++stamp);
        run("un .cpp", level, r);
        appendComment(assets / header_rel, ++stamp);
        run("una cabecera", level, r);
    }
    return 0;
}
