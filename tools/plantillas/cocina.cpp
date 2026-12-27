// Cocina de las plantillas: pasa los modelos fuente (glTF) a los .crdata de un
// proyecto y saca sus clips a .cranim. Solo para quien prepara las plantillas:
//   CramionCocina modelo <origen> <carpeta destino> <animado 0|1> [lod: auto|no] [juntar 0|1]
//   CramionCocina lote <lista.json>   [{"de": "x.glb", "a": "carpeta", "animado": false, "lod": "auto", "juntar": true, "clips": "carpeta"}]
//   CramionCocina clips <modelo.crdata> <carpeta destino>
//   CramionCocina mira <modelo.crdata>
#include <CramionCore/CramionCore.h>
#include <CramionCore/asset/AssetManager.h>
#include <CramionCore/asset/Importer.h>
#include <CramionCore/ecs/AnimatorController.h>

#include <nlohmann/json.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace cramion;
namespace fs = std::filesystem;

namespace {

std::uint64_t huella(const std::string& s, std::uint64_t h) {
    for (const unsigned char c : s) h = (h ^ c) * 0x100000001b3ull;
    return h;
}

int modelo(const fs::path& origen, const fs::path& destino, bool animado, const std::string& lod, bool juntar) {
    fs::create_directories(destino);
    std::error_code ec;
    fs::remove(destino / (origen.stem().string() + ".crdata"), ec);
    assets::ModelImportSettings s{};
    s.animated = animado;
    s.combine_meshes = juntar;
    if (lod == "no") s.lod_mode = assets::ModelLodMode::Off;
    const assets::ImportResult r = assets::importModel(origen, destino, s);
    if (!r.ok) {
        std::printf("FALLO %s: %s\n", origen.string().c_str(), r.message.c_str());
        return 1;
    }
    // Se reescribe sin la ruta del original (es de quien lo preparo) y con un
    // UUID que sale del nombre: rehacer un modelo no rompe lo que lo usa.
    const std::string nombre = destino.filename().string() + "/" + origen.stem().string();
    const Uuid uuid{huella(nombre, 0xcbf29ce484222325ull), huella(nombre, 0x9ae16a3b2f90404full) | 0x8000000000000000ull};
    const auto m = assets::AssetManager::readModel(uuid, r.info.path, origen.stem().string(), false);
    if (!m) return 1;
    std::vector<asset::ModelData> partes;
    for (const auto& p : m->parts) partes.push_back(*p);
    std::string error;
    if (!assets::writeGeneratedModel(r.info.path, uuid, origen.stem().string(), m->nodes, partes, &error, m->animated)) {
        std::printf("FALLO %s: %s\n", origen.string().c_str(), error.c_str());
        return 1;
    }
    std::printf("BIEN %s %s\n", uuid.toString().c_str(), r.info.path.string().c_str());
    return 0;
}

int clips(const fs::path& modelo, const fs::path& destino) {
    fs::create_directories(destino);
    const auto m = assets::AssetManager::readModel(Uuid::generate(), modelo, modelo.stem().string(), false);
    if (!m || m->parts.empty()) return 1;
    int n = 0;
    for (const asset::AnimationClip& c : m->parts[0]->animations) {
        std::string error;
        if (!ecs::saveAnimationClip(*m->parts[0], c, destino / (c.name + ".cranim"), &error)) {
            std::printf("FALLO %s: %s\n", c.name.c_str(), error.c_str());
            return 1;
        }
        ++n;
    }
    std::printf("BIEN %d clips\n", n);
    return 0;
}

int lote(const fs::path& lista) {
    std::ifstream f(lista);
    int fallos = 0;
    for (const nlohmann::json& q : nlohmann::json::parse(f)) {
        const fs::path de = q.at("de").get<std::string>(), a = q.at("a").get<std::string>();
        if (modelo(de, a, q.value("animado", false), q.value("lod", "auto"), q.value("juntar", true)) != 0) ++fallos;
        const std::string c = q.value("clips", "");
        if (!c.empty()) fallos += clips(a / (de.stem().string() + ".crdata"), c);
    }
    std::printf("LOTE %d fallos\n", fallos);
    return fallos == 0 ? 0 : 1;
}

int mira(const fs::path& modelo) {
    const auto m = assets::AssetManager::readModel(Uuid::generate(), modelo, modelo.stem().string(), false);
    if (!m) return 1;
    std::printf("%s: %zu nodos, %zu piezas, animado %d\n", m->name.c_str(), m->nodes.size(), m->parts.size(), m->animated ? 1 : 0);
    for (std::size_t i = 0; i < m->nodes.size() && i < 60; ++i) {
        const auto& n = m->nodes[i];
        std::printf("  nodo %zu '%s' padre %d pieza %d pos %.3f %.3f %.3f\n", i, n.name.c_str(), n.parent, n.part, n.local.m[3][0], n.local.m[3][1], n.local.m[3][2]);
    }
    for (std::size_t i = 0; i < m->parts.size() && i < 60; ++i) {
        const auto& p = *m->parts[i];
        std::printf("  pieza %zu '%s' vertices %zu triangulos %zu submallas %zu materiales %zu texturas %zu huesos %zu clips %zu\n", i, p.name.c_str(), p.vertices.size(),
                    p.indices.size() / 3, p.submeshes.size(), p.materials.size(), p.textures.size(), p.nodes.size(), p.animations.size());
        for (const auto& a : p.animations) std::printf("    clip '%s' %.3f s, %zu pistas\n", a.name.c_str(), a.duration, a.channels.size());
        for (const auto& t : p.textures) std::printf("    textura '%s' %u x %u, %zu KB\n", t.name.c_str(), t.width, t.height, t.encoded.size() / 1024);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string que = argc > 1 ? argv[1] : "";
    try {
        if (que == "modelo" && argc > 4) return modelo(argv[2], argv[3], std::string(argv[4]) == "1", argc > 5 ? argv[5] : "auto", argc <= 6 || std::string(argv[6]) == "1");
        if (que == "clips" && argc > 3) return clips(argv[2], argv[3]);
        if (que == "lote" && argc > 2) return lote(argv[2]);
        if (que == "mira" && argc > 2) return mira(argv[2]);
    } catch (const std::exception& e) {
        std::printf("FALLO %s\n", e.what());
        return 1;
    }
    std::printf("CramionCocina modelo|clips|mira ...\n");
    return 2;
}
