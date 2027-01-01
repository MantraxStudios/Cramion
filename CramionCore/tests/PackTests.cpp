// Pruebas de los paquetes .crpack (escribir, leer el indice, descomprimir,
// detectar danos), en consola.
#include "CramionCore/asset/AssetDatabase.h"
#include "CramionCore/asset/BakedLightingFile.h"
#include "CramionCore/project/DataPack.h"
#include "CramionCore/project/Pack.h"
#include "CramionCore/project/PackMount.h"
#include "asset/CrData.h"  // interna de CramionAssets (src/asset)

#include <CramionFX/asset/ModelCache.h>
#include <CramionFX/core/Vfs.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>

using namespace cramion;

// Flujo que no se puede buscar (sin seekoff: tellg da -1), para probar que
// readModelPayload no exige saber la posicion (revision ROADMAP 3.6).
struct NoSeekBuf : std::streambuf {
    explicit NoSeekBuf(std::string bytes) : data(std::move(bytes)) { setg(data.data(), data.data(), data.data() + data.size()); }
    std::string data;
};

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "OK   " : "FALLO", what);
    if (!ok) ++failures;
}

std::string readAll(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

int main() {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_pack_test";
    std::filesystem::remove_all(root);
    const std::filesystem::path src = root / "src";
    std::filesystem::create_directories(src / "Assets" / "Modelos");

    // Texto repetitivo (comprime mucho), binario aleatorio de 3 MB (varios
    // bloques), un archivo vacio y una ruta con acentos.
    std::string text;
    for (int i = 0; i < 20000; ++i) text += "entidad " + std::to_string(i % 17) + " posicion 1 2 3\n";
    std::string noise(3u << 20, '\0');
    std::mt19937 rng(7);
    for (char& c : noise) c = static_cast<char>(rng());
    std::ofstream(src / "Assets" / "escena.crscene", std::ios::binary) << text;
    std::ofstream(src / "Assets" / "Modelos" / "ruido.bin", std::ios::binary) << noise;
    std::ofstream(src / "Assets" / "vacio.txt", std::ios::binary);
    const std::filesystem::path accented = src / "Assets" / std::filesystem::path(u8"canción.txt");
    std::ofstream(accented, std::ios::binary) << "print('hola')";

    std::vector<project::PackInput> inputs = {
        {src / "Assets" / "escena.crscene", "Assets/escena.crscene"},
        {src / "Assets" / "Modelos" / "ruido.bin", "Assets/Modelos/ruido.bin"},
        {src / "Assets" / "vacio.txt", "Assets/vacio.txt"},
        {accented, reinterpret_cast<const char*>(u8"Assets/canción.txt")},
    };
    const std::filesystem::path pack = root / "Juego.crpack";
    std::uint64_t last_progress = 0;
    std::string error;
    const bool written = project::writePack(pack, inputs, 3, [&](std::uint64_t done, const std::string&) {
        last_progress = done;
        return true;
    }, &error);
    check(written, "escribe el paquete");
    if (!written) std::printf("    %s\n", error.c_str());
    const std::uint64_t original = text.size() + noise.size() + 13;
    std::printf("  (original %llu bytes, paquete %llu bytes)\n", static_cast<unsigned long long>(original),
                static_cast<unsigned long long>(std::filesystem::file_size(pack)));
    check(std::filesystem::file_size(pack) < original, "comprime (el texto)");
    check(last_progress == original, "el progreso llega al total");

    std::vector<project::PackEntry> entries;
    check(project::readPackIndex(pack, entries, &error) && entries.size() == 4, "lee el indice");

    const std::filesystem::path out = root / "out";
    check(project::extractPack(pack, out, {}, &error), "descomprime");
    check(readAll(out / "Assets" / "escena.crscene") == text, "texto identico");
    check(readAll(out / "Assets" / "Modelos" / "ruido.bin") == noise, "binario identico (varios bloques)");
    check(std::filesystem::exists(out / "Assets" / "vacio.txt") && std::filesystem::file_size(out / "Assets" / "vacio.txt") == 0,
          "archivo vacio");
    check(readAll(out / "Assets" / std::filesystem::path(u8"canción.txt")) == "print('hola')", "ruta con acentos");

    const std::string id = project::packId(pack);
    check(!id.empty() && id == project::packId(pack), "identificador estable");

    // Cancelar a mitad: no deja el paquete a medias.
    const std::filesystem::path cancelled = root / "Cancelado.crpack";
    check(!project::writePack(cancelled, inputs, 3, [](std::uint64_t done, const std::string&) { return done < 1000; }, &error) &&
              !std::filesystem::exists(cancelled),
          "cancelar no deja archivo");

    // Rutas peligrosas.
    std::vector<project::PackInput> evil = {{src / "Assets" / "vacio.txt", "../fuera.txt"}};
    check(!project::writePack(root / "Malo.crpack", evil, 3, {}, &error), "rechaza rutas con ..");

    // Un byte cambiado dentro de los datos: el checksum lo detecta.
    {
        std::fstream f(pack, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(static_cast<std::streamoff>(entries[1].offset + entries[1].compressed / 2));
        f.put('\x5A');
        f.seekp(static_cast<std::streamoff>(entries[1].offset + entries[1].compressed / 2 + 1));
        f.put('\xA5');
    }
    check(!project::extractPack(pack, root / "out2", {}, &error), "detecta un paquete danado");
    std::printf("    (%s)\n", error.c_str());
    check(!project::readPackIndex(src / "Assets" / "escena.crscene", entries, &error), "rechaza lo que no es .crpack");

    // --- DataPacks: una escena con todo lo que usa ---
    {
        const std::filesystem::path game = root / "dp_game" / "Assets";
        const auto write = [](const std::filesystem::path& f, const std::string& text) {
            std::filesystem::create_directories(f.parent_path());
            std::ofstream(f, std::ios::binary) << text;
        };
        write(game / "Escenas" / "Nivel1.crscene",
              "{\"entities\":[{\"CppScript\":{\"script\":\"Scripts/Jugador.cpp\"}},{\"AudioSource\":{\"clip\":\"Sonidos/viento.wav\"}}]}");
        write(game / "Scripts" / "Jugador.cpp", "// jugador\nAudio::playOneShot(\"Sonidos/disparo.wav\");\nScene::load(\"Nivel2\");\n");
        write(game / "Sonidos" / "viento.wav", "RIFFviento");
        write(game / "Sonidos" / "disparo.wav", "RIFFdisparo");
        write(game / "Escenas" / "Nivel2.crscene", "{\"entities\":[]}");
        write(game / "NoUsado" / "grande.png", std::string(5000, 'x'));

        assets::AssetDatabase database;
        database.open(game);
        const project::DataPackCollection deps =
            project::collectDependencies({game / "Escenas" / "Nivel1.crscene"}, game, database);
        const auto has = [&](const char* name) {
            for (const auto& f : deps.files) {
                if (f.filename() == name) return true;
            }
            return false;
        };
        check(deps.files.size() == 5 && has("Nivel1.crscene") && has("Jugador.cpp") && has("viento.wav") &&
                  has("disparo.wav") && has("Nivel2.crscene") && !has("grande.png"),
              "DataPack: dependencias de la escena (script, sonidos, escena por nombre) y nada mas");

        const std::filesystem::path pack_file = root / "Nivel1.datapack";
        project::DataPackManifest written;
        check(project::writeDataPack(pack_file, "Nivel1", {game / "Escenas" / "Nivel1.crscene"}, deps, game, "test", 3, {},
                                     &error, &written),
              "DataPack: se escribe");
        project::DataPackManifest manifest;
        check(project::readDataPackManifest(pack_file, manifest, &error) && manifest.name == "Nivel1" &&
                  manifest.scenes.size() == 1 && manifest.scenes[0] == "Escenas/Nivel1.crscene" &&
                  manifest.files.size() == 5,
              "DataPack: manifiesto sin extraer");

        // Montar en otro juego que ya tiene un archivo con el mismo nombre.
        const std::filesystem::path other = root / "dp_other" / "Assets";
        write(other / "Sonidos" / "viento.wav", "DEL JUEGO");
        project::DataPackMount mount;
        const std::filesystem::path journal = root / "dp_other" / "journal.txt";
        check(project::mountDataPack(pack_file, other, mount, &error, journal) && mount.written.size() == 4 &&
                  mount.kept.size() == 1,
              "DataPack: se monta sin sobrescribir lo que existe");
        std::ifstream kept(other / "Sonidos" / "viento.wav", std::ios::binary);
        std::string kept_text((std::istreambuf_iterator<char>(kept)), std::istreambuf_iterator<char>());
        kept.close();
        check(kept_text == "DEL JUEGO" && std::filesystem::exists(other / "Scripts" / "Jugador.cpp"),
              "DataPack: el archivo del juego queda intacto");
        project::unmountDataPack(mount, other, journal);
        check(!std::filesystem::exists(other / "Scripts") && std::filesystem::exists(other / "Sonidos" / "viento.wav"),
              "DataPack: desmontar borra lo suyo y sus carpetas vacias");
        // Diario: un montaje que no se desmonto se limpia al abrir.
        project::DataPackMount again;
        project::mountDataPack(pack_file, other, again, &error, journal);
        project::cleanupDataPackJournal(journal, other);
        check(!std::filesystem::exists(other / "Escenas" / "Nivel2.crscene") && !std::filesystem::exists(journal),
              "DataPack: el diario limpia montajes olvidados");

        // Objetos: un prefab (con su script) en vez de una escena.
        write(game / "Prefabs" / "Coche.crprefab", "{\"entities\":[{\"CppScript\":{\"script\":\"Scripts/Jugador.cpp\"}}]}");
        database.refresh();
        const project::DataPackCollection object_deps =
            project::collectDependencies({game / "Prefabs" / "Coche.crprefab"}, game, database);
        const std::filesystem::path object_pack = root / "Coche.datapack";
        project::DataPackManifest objects;
        check(object_deps.files.size() == 4 &&
                  project::writeDataPack(object_pack, "Coche", {game / "Prefabs" / "Coche.crprefab"}, object_deps, game,
                                         "test", 3, {}, &error) &&
                  project::readDataPackManifest(object_pack, objects, &error) && objects.scenes.empty() &&
                  objects.objects.size() == 1 && objects.objects[0] == "Prefabs/Coche.crprefab",
              "DataPack: objetos (prefab) con sus dependencias en \"objects\"");
    }

    // --- Tamanos enormes en el indice de un .crpack (fuzzing): readPackFile
    // y extractPack fallan sin reservar memoria de mas ---
    {
        const std::filesystem::path dir = root / "tam";
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "a.txt", std::ios::binary) << "contenido corto";
        const std::filesystem::path big = dir / "Grande.crpack";
        check(project::writePack(big, {{dir / "a.txt", "a.txt"}}, 3, {}, &error), "paquete de un archivo");
        // Sin las sumas (CRPX, 3.0), como un paquete de antes, el indice va al
        // final: su ultimo campo es el tamano original. (Con ellas, la suma
        // final ya detecta cualquier cambio en el indice.)
        {
            std::uint64_t index = 0;
            {
                std::ifstream f(big, std::ios::binary);
                f.seekg(12);
                f.read(reinterpret_cast<char*>(&index), sizeof(index));
            }
            std::filesystem::resize_file(big, index + 2 + 5 + 24);  // u16 + "a.txt" + 3 x u64
        }
        {
            std::fstream f(big, std::ios::binary | std::ios::in | std::ios::out);
            f.seekp(-8, std::ios::end);
            const std::uint64_t huge = 1ull << 40;
            f.write(reinterpret_cast<const char*>(&huge), sizeof(huge));
        }
        std::string data;
        check(!project::readPackFile(big, "a.txt", data, &error), "tamano enorme: readPackFile falla (sin reservar 1 TB)");
        check(!project::extractPack(big, dir / "out", {}, &error), "tamano enorme: extractPack falla");

        // Ruta del indice con UTF-8 no valido: antes std::filesystem::path lanzaba.
        const std::filesystem::path bad = dir / "Utf8.crpack";
        check(project::writePack(bad, {{dir / "a.txt", "a.txt"}}, 3, {}, &error), "paquete para romper la ruta");
        {
            std::fstream f(bad, std::ios::binary | std::ios::in | std::ios::out);
            std::uint64_t index = 0;
            f.seekg(12);
            f.read(reinterpret_cast<char*>(&index), sizeof(index));
            f.seekp(static_cast<std::streamoff>(index + 2));  // tras el u16 del largo
            const char invalid[2] = {static_cast<char>(0xC3), static_cast<char>(0x28)};
            f.write(invalid, 2);
        }
        std::vector<project::PackEntry> bad_entries;
        check(!project::readPackIndex(bad, bad_entries, &error), "ruta con UTF-8 no valido: paquete danado (sin excepcion)");

        // Manifiestos de DataPack con otros tipos: no son DataPacks (antes type_error).
        for (const char* text : {"[1, 2]", "{\"format\": 5}", "{\"format\": \"cramion-datapack\", \"files\": 5}"}) {
            std::ofstream(dir / "datapack.json", std::ios::binary) << text;
            const std::filesystem::path odd = dir / "Raro.datapack";
            project::DataPackManifest m;
            check(project::writePack(odd, {{dir / "datapack.json", "datapack.json"}}, 3, {}, &error) &&
                      !project::readDataPackManifest(odd, m, &error),
                  "manifiesto con otro tipo: no es un DataPack (sin excepcion)");
        }
    }

    // --- .crdata con tamanos enormes (fuzzing): se rechazan sin reservar ---
    {
        const std::filesystem::path dir = root / "crdata";
        std::filesystem::create_directories(dir);
        assets::crdata::Header header;
        header.type = assets::AssetType::Environment;
        header.name = "Cielo";
        header.source = "cielo.hdr";
        header.settings_json = "{}";
        // Cabecera: firma, version, tipo, UUID y tres cadenas (u64 + texto).
        const std::streamoff header_size = 8 + 4 + 4 + 16 + (8 + 5) + (8 + 9) + (8 + 2);
        const auto patch = [](const std::filesystem::path& f, std::streamoff at, const void* value, std::size_t n) {
            std::fstream s(f, std::ios::binary | std::ios::in | std::ios::out);
            s.seekp(at);
            s.write(static_cast<const char*>(value), static_cast<std::streamsize>(n));
        };
        const std::filesystem::path sky = dir / "cielo.crdata";
        assets::crdata::writeEnvironment(sky, header, ".hdr", std::vector<std::uint8_t>(10, 7));
        assets::crdata::Header h;
        std::string extension;
        std::vector<std::uint8_t> bytes;
        check(assets::crdata::readEnvironment(sky, h, extension, bytes) && bytes.size() == 10 && extension == ".hdr",
              ".crdata: cielo de ida y vuelta");
        const std::uint64_t huge = 1ull << 50;
        patch(sky, header_size, &huge, 8);                 // payload_bytes
        patch(sky, header_size + 8 + 8 + 4, &huge, 8);     // bytes del .hdr
        check(!assets::crdata::readEnvironment(sky, h, extension, bytes), ".crdata: cielo con tamano enorme se rechaza");

        header.type = assets::AssetType::Model;
        assets::crdata::ModelContent model;
        model.nodes.resize(1);
        model.nodes[0].name = "Raiz";
        const std::filesystem::path mesh = dir / "modelo.crdata";
        assets::crdata::writeModel(mesh, header, model);
        assets::crdata::ModelContent read;
        check(assets::crdata::readModel(mesh, h, read) && read.nodes.size() == 1 && read.nodes[0].name == "Raiz",
              ".crdata: modelo de ida y vuelta");
        const std::uint32_t many = (1u << 24) - 1;
        patch(mesh, header_size + 8, &many, 4);            // numero de nodos
        check(!assets::crdata::readModel(mesh, h, read), ".crdata: 16 M de nodos en un archivo pequeno se rechaza");
    }

    // --- Contenido de un modelo (ModelCache): los contadores se comprueban
    // contra lo que queda en el flujo, y un flujo sin posicion se lee como
    // antes (revision) ---
    {
        asset::ModelData model;
        model.name = "Caja";
        model.materials.resize(1);
        model.materials[0].name = "Madera";
        model.nodes.resize(2);
        model.nodes[0].name = "Raiz";
        std::ostringstream out(std::ios::binary);
        asset::writeModelPayload(out, model);
        const std::string bytes = out.str();
        const auto good = [](const asset::ModelData& m) {
            return m.name == "Caja" && m.materials.size() == 1 && m.materials[0].name == "Madera" && m.nodes.size() == 2 &&
                   m.nodes[0].name == "Raiz";
        };
        {
            std::istringstream in(bytes, std::ios::binary);
            asset::ModelData read;
            check(asset::readModelPayload(in, read) && good(read), "modelo: ida y vuelta");
        }
        {
            std::string bad = bytes;
            const std::uint64_t huge = 1ull << 40;  // largo del nombre (lo primero)
            std::memcpy(bad.data(), &huge, sizeof(huge));
            std::istringstream in(bad, std::ios::binary);
            asset::ModelData read;
            check(!asset::readModelPayload(in, read), "modelo: nombre de 1 TB se rechaza sin reservarlo");
        }
        {
            NoSeekBuf buffer(bytes);
            std::istream in(&buffer);
            asset::ModelData read;
            check(asset::readModelPayload(in, read) && good(read), "modelo: flujo sin posicion se lee como antes");
        }
    }

    // --- DataPack con rutas absolutas en el manifiesto (fuzzing): se saltan
    // esas entradas y el resto se monta; nada se escribe fuera de Assets ---
    {
        const std::filesystem::path dir = root / "dp_abs";
        std::filesystem::create_directories(dir);
        const std::filesystem::path outside = dir / "fuera.txt";
        std::string outside_text;
        for (char8_t c : outside.generic_u8string()) outside_text += static_cast<char>(c);
        const nlohmann::json manifest = {{"format", "cramion-datapack"},
                                         {"name", "Abs"},
                                         {"files", {"bueno.txt", outside_text, "/raiz.txt", "C:relativa.txt"}}};
        std::ofstream(dir / "datapack.json", std::ios::binary) << manifest.dump();
        std::ofstream(dir / "bueno.txt", std::ios::binary) << "bien";
        const std::vector<project::PackInput> dp_inputs = {{dir / "datapack.json", "datapack.json"},
                                                           {dir / "bueno.txt", "Assets/bueno.txt"}};
        const std::filesystem::path dp_file = dir / "Abs.datapack";
        const std::filesystem::path assets = dir / "Assets";
        std::filesystem::create_directories(assets);
        project::DataPackMount mount;
        check(project::writePack(dp_file, dp_inputs, 3, {}, &error) &&
                  project::mountDataPack(dp_file, assets, mount, &error) && mount.written.size() == 1 &&
                  readAll(assets / "bueno.txt") == "bien",
              "DataPack: rutas absolutas del manifiesto se saltan (el resto se monta)");
        check(!std::filesystem::exists(outside), "DataPack: nada fuera de Assets");
        project::unmountDataPack(mount, assets);
    }

    // --- Integridad (ROADMAP 3.5): XXH64, sumas por bloque (CRPX) y el
    // manifiesto de la carpeta descomprimida ---
    {
        check(project::xxh64("", 0) == 0xEF46DB3751D8E999ull && project::xxh64("abc", 3) == 0x44BC2CF5AD770999ull,
              "XXH64: valores conocidos");
        std::string pattern(1000, '\0');
        for (std::size_t i = 0; i < pattern.size(); ++i) pattern[i] = static_cast<char>((i * 31 + 7) & 0xFF);
        check(project::xxh64(pattern.data(), pattern.size()) == 0x99594F4828043D35ull &&
                  project::xxh64(pattern.data(), pattern.size(), 42) == 0xEBBB006470311EBCull,
              "XXH64: 1000 bytes, con y sin semilla");
        {
            project::Xxh64 h;
            for (std::size_t at = 0, step = 1; at < pattern.size(); at += step, step = step * 3 % 61 + 1)
                h.update(pattern.data() + at, std::min(step, pattern.size() - at));
            check(h.digest() == 0x99594F4828043D35ull, "XXH64: por trozos de tamanos distintos da lo mismo");
        }

        const std::filesystem::path dir = root / "integridad";
        std::filesystem::create_directories(dir / "src" / "Assets");
        std::string big((5u << 19) + 123, '\0');  // 2.5 MiB y algo: tres bloques
        std::mt19937 gen(11);
        for (char& c : big) c = static_cast<char>(gen() % 7);
        const std::string small = "config=1\nnivel=3\n";
        std::ofstream(dir / "src" / "Assets" / "grande.bin", std::ios::binary) << big;
        std::ofstream(dir / "src" / "Assets" / "config.ini", std::ios::binary) << small;
        std::ofstream(dir / "src" / "Assets" / "vacio.dat", std::ios::binary);
        const std::vector<project::PackInput> files = {
            {dir / "src" / "Assets" / "grande.bin", "Assets/grande.bin"},
            {dir / "src" / "Assets" / "config.ini", "Assets/config.ini"},
            {dir / "src" / "Assets" / "vacio.dat", "Assets/vacio.dat"},
        };
        const std::filesystem::path sums_pack = dir / "Sumas.crpack";
        check(project::writePack(sums_pack, files, 3, {}, &error), "sumas: escribe el paquete");
        std::vector<project::PackEntry> list;
        check(project::readPackIndex(sums_pack, list, &error) && list.size() == 3, "sumas: lee el indice y la extension");
        if (list.size() == 3) {
            check(list[0].hash_block == (1u << 20) && list[0].block_hashes.size() == 3 &&
                      list[0].hash == project::xxh64(big.data(), big.size()) &&
                      list[0].block_hashes[2] == project::xxh64(big.data() + (2u << 20), big.size() - (2u << 20)),
                  "sumas: XXH64 del archivo y de cada bloque de 1 MiB");
            check(list[1].block_hashes.size() == 1 && list[2].block_hashes.empty() && list[2].hash == project::xxh64("", 0),
                  "sumas: archivo pequeno (un bloque) y vacio (ninguno)");
            // El checksum de cada frame de zstd son los 32 bits bajos del
            // XXH64 del contenido: la implementacion contra la de zstd.
            const std::string packed = readAll(sums_pack);
            std::uint32_t big_sum = 0;
            std::uint32_t small_sum = 0;
            std::memcpy(&big_sum, packed.data() + list[0].offset + list[0].compressed - 4, 4);
            std::memcpy(&small_sum, packed.data() + list[1].offset + list[1].compressed - 4, 4);
            check(big_sum == static_cast<std::uint32_t>(list[0].hash) && small_sum == static_cast<std::uint32_t>(list[1].hash),
                  "XXH64: coincide con el checksum de zstd");
        }
        check(project::extractPack(sums_pack, dir / "out", {}, &error) && readAll(dir / "out" / "Assets" / "grande.bin") == big,
              "sumas: descomprime comprobando cada bloque");

        // Donde esta cada cosa, para estropearlas a mano.
        const std::string raw = readAll(sums_pack);
        std::uint64_t index = 0;
        std::memcpy(&index, raw.data() + 12, 8);
        std::size_t index_end = static_cast<std::size_t>(index);
        for (int i = 0; i < 3; ++i) {
            std::uint16_t len = 0;
            std::memcpy(&len, raw.data() + index_end, 2);
            index_end += 2 + len + 24;
        }
        check(raw.compare(index_end, 4, "CRPX") == 0, "sumas: la extension va justo detras del indice");
        const auto save = [&](const std::string& bytes, const char* name) {
            std::ofstream(dir / name, std::ios::binary) << bytes;
            return dir / name;
        };
        // Un lector de antes para al final del indice; un paquete sin la
        // extension (de antes) se sigue leyendo, sin sumas.
        {
            const std::filesystem::path old = save(raw.substr(0, index_end), "Antiguo.crpack");
            std::vector<project::PackEntry> old_list;
            check(project::readPackIndex(old, old_list, &error) && old_list.size() == 3 && old_list[0].hash_block == 0 &&
                      project::extractPack(old, dir / "out_old", {}, &error) &&
                      readAll(dir / "out_old" / "Assets" / "grande.bin") == big,
                  "sumas: un paquete sin extension (de antes) se lee igual");
        }
        // Una suma de bloque cambiada (con la suma final rehecha): la
        // descompresion para en ese bloque.
        {
            std::string bytes = raw;
            bytes[index_end + 16 + 8 + 3] ^= 0x10;  // primer bloque de Assets/grande.bin
            const std::uint64_t sum = project::xxh64(bytes.data() + index, bytes.size() - 8 - index);
            std::memcpy(bytes.data() + bytes.size() - 8, &sum, 8);
            const std::filesystem::path tampered = save(bytes, "Bloque.crpack");
            std::vector<project::PackEntry> tampered_list;
            const bool index_ok = project::readPackIndex(tampered, tampered_list, &error);
            const bool extracted = project::extractPack(tampered, dir / "out_bloque", {}, &error);
            check(index_ok && !extracted && error.find("grande.bin, bloque 1") != std::string::npos,
                  "sumas: un bloque que no coincide para la descompresion");
            std::printf("    (%s)\n", error.c_str());
        }
        // La extension o el indice estropeados (sin rehacer la suma final).
        {
            std::string bytes = raw;
            bytes[index_end + 16 + 2] ^= 0x01;
            std::vector<project::PackEntry> bad_list;
            check(!project::readPackIndex(save(bytes, "Extension.crpack"), bad_list, &error) &&
                      error.find("sumas") != std::string::npos,
                  "sumas: una extension estropeada se detecta al leer el indice");
            bytes = raw;
            bytes[static_cast<std::size_t>(index) + 2 + 17] ^= 0x01;  // posicion de Assets/grande.bin: 20 -> 21
            check(!project::readPackIndex(save(bytes, "Indice.crpack"), bad_list, &error) &&
                      error.find("sumas") != std::string::npos,
                  "sumas: un indice cambiado (que parece valido) se detecta al leerlo");
        }

        // --- Carpeta descomprimida: manifiesto, comprobacion y reparacion ---
        const std::filesystem::path game = dir / "Juego";
        const std::string pack_id = project::packId(sums_pack);
        check(project::checkPackFolder(game, pack_id, project::PackCheck::Quick).full,
              "carpeta: sin descomprimir, la pide entera");
        check(project::extractPackFolder(sums_pack, game, pack_id, {}, &error) &&
                  std::filesystem::exists(game / ".crpack_manifest") && std::filesystem::exists(game / ".crpack_id"),
              "carpeta: descomprime con manifiesto e id");
        {
            const project::PackFolderCheck c = project::checkPackFolder(game, pack_id, project::PackCheck::Full);
            check(!c.full && c.repair.empty(), "carpeta: recien descomprimida esta bien (comprobacion completa)");
        }
        check(project::checkPackFolder(game, "otro", project::PackCheck::Quick).full, "carpeta: otro paquete, entera otra vez");

        // Un archivo cambiado (otro tamano) y otro borrado: la comprobacion
        // rapida los ve y se vuelven a sacar del paquete.
        std::ofstream(game / "Assets" / "config.ini", std::ios::binary) << "config=trampa\n";
        std::filesystem::remove(game / "Assets" / "vacio.dat");
        {
            const project::PackFolderCheck c = project::checkPackFolder(game, pack_id, project::PackCheck::Quick);
            check(!c.full && c.repair.size() == 2 && c.repair_bytes == small.size(),
                  "carpeta: detecta un archivo cambiado y uno borrado");
            check(project::repairPackFolder(sums_pack, game, c.repair, {}, &error) &&
                      readAll(game / "Assets" / "config.ini") == small && std::filesystem::exists(game / "Assets" / "vacio.dat"),
                  "carpeta: los vuelve a sacar del paquete");
            check(project::checkPackFolder(game, pack_id, project::PackCheck::Quick).repair.empty(),
                  "carpeta: reparada, la comprobacion queda limpia");
        }
        // Mismo tamano y otra fecha (lo normal al editar un archivo): la rapida
        // lo ve (en Android cuenta que file_size y last_write_time salgan del
        // mismo stat).
        {
            const std::filesystem::path f = game / "Assets" / "grande.bin";
            const auto when = std::filesystem::last_write_time(f);
            {
                std::fstream s(f, std::ios::binary | std::ios::in | std::ios::out);
                s.seekp(2000);
                s.put(static_cast<char>(big[2000] ^ 0x33));
            }
            std::filesystem::last_write_time(f, when + std::chrono::seconds(5));
            const project::PackFolderCheck c = project::checkPackFolder(game, pack_id, project::PackCheck::Quick);
            check(!c.full && c.repair.size() == 1 && c.repair[0] == "Assets/grande.bin",
                  "carpeta: la rapida ve un archivo cambiado con el mismo tamano y otra fecha");
            check(project::repairPackFolder(sums_pack, game, c.repair, {}, &error) && readAll(f) == big &&
                      project::checkPackFolder(game, pack_id, project::PackCheck::Quick).repair.empty(),
                  "carpeta: lo repara y la comprobacion queda limpia");
        }
        // Mismo tamano y misma fecha: la rapida (tamano y fecha) no tiene por
        // que verlo; la completa, si.
        {
            const std::filesystem::path f = game / "Assets" / "grande.bin";
            const auto when = std::filesystem::last_write_time(f);
            {
                std::fstream s(f, std::ios::binary | std::ios::in | std::ios::out);
                s.seekp(1000);
                s.put(static_cast<char>(big[1000] ^ 0x55));
            }
            std::filesystem::last_write_time(f, when);
            std::printf("    (la rapida ve %zu cambiado(s) con el mismo tamano y la misma fecha)\n",
                        project::checkPackFolder(game, pack_id, project::PackCheck::Quick).repair.size());
            const project::PackFolderCheck c = project::checkPackFolder(game, pack_id, project::PackCheck::Full);
            check(c.repair.size() == 1 && c.repair[0] == "Assets/grande.bin", "carpeta: la completa lo ve por su XXH64");
            check(project::repairPackFolder(sums_pack, game, c.repair, {}, &error) && readAll(f) == big,
                  "carpeta: y lo repara");
        }
        // Otra version del paquete: solo se saca lo que cambio; lo que ya no lleva y lo que
        // dejo el juego, fuera.
        {
            const std::string extra(5000, 'n');
            const std::string changed = "config=2\n";
            const std::filesystem::path source = dir / "src" / "Assets";
            std::ofstream(source / "config2.ini", std::ios::binary) << changed;
            std::ofstream(source / "nuevo.bin", std::ios::binary) << extra;
            const std::filesystem::path next = dir / "Siguiente.crpack";
            const std::vector<project::PackInput> inputs = {{source / "grande.bin", "Assets/grande.bin"},
                                                            {source / "config2.ini", "Assets/config.ini"},
                                                            {source / "nuevo.bin", "Assets/vacio.dat/nuevo.bin"},
                                                            {source / "config2.ini", "ProjectSettings/CVars.json"},
                                                            {source / "config2.ini", "Juego.crproj"}};
            check(project::writePack(next, inputs, 3, {}, &error), "actualizar: la version siguiente");
            const std::string next_id = project::packId(next);
            std::ofstream(game / "Assets" / "partida.txt", std::ios::binary) << "lo que escribio el juego";
            const auto when = std::filesystem::last_write_time(game / "Assets" / "grande.bin");
            std::uint64_t total = 0;
            for (const project::PackInput& i : inputs) total += std::filesystem::file_size(i.source);
            std::uint64_t first = ~0ull;
            std::uint64_t last = 0;
            project::PackUnpack how;
            int early = 0;  // veces que aviso, y si entonces estaba solo lo de la raiz
            how.settings_ready = [&] {
                early += readAll(game / "Juego.crproj") == changed && readAll(game / "ProjectSettings" / "CVars.json") == changed &&
                                 !std::filesystem::exists(game / "Assets" / "vacio.dat" / "nuevo.bin")
                             ? 1
                             : 100;
            };
            const auto progress = [&](std::uint64_t done, const std::string&) {
                first = std::min(first, done);
                last = done;
                return true;
            };
            check(project::checkPackFolder(game, next_id, project::PackCheck::Quick).full, "actualizar: la carpeta es de la otra");
            error.clear();
            check(project::extractPackFolder(next, game, next_id, progress, &error, 0, 0, &how), "actualizar: descomprime");
            if (!error.empty()) std::printf("    (%s)\n", error.c_str());
            check(how.unpacked == extra.size() + 3 * changed.size() && first >= big.size() && last == total,
                  "actualizar: solo lo que cambio, y la barra empieza por lo que ya estaba");
            check(early == 1, "actualizar: avisa cuando estan el proyecto y sus ajustes, antes que lo demas");
            how.settings_ready = {};
            check(std::filesystem::last_write_time(game / "Assets" / "grande.bin") == when && readAll(game / "Assets" / "grande.bin") == big,
                  "actualizar: lo que no cambia no se vuelve a escribir");
            check(readAll(game / "Assets" / "config.ini") == changed && readAll(game / "Assets" / "vacio.dat" / "nuevo.bin") == extra,
                  "actualizar: lo cambiado y lo nuevo (una carpeta donde habia un archivo)");
            check(!std::filesystem::exists(game / "Assets" / "partida.txt"),
                  "actualizar: lo que sobra, fuera");
            {
                const project::PackFolderCheck c = project::checkPackFolder(game, next_id, project::PackCheck::Full);
                check(!c.full && c.repair.empty(), "actualizar: la carpeta queda como recien descomprimida");
            }
            // Tocado a mano antes de actualizar: se saca otra vez.
            {
                std::fstream s(game / "Assets" / "grande.bin", std::ios::binary | std::ios::in | std::ios::out);
                s.seekp(3000);
                s.put(static_cast<char>(big[3000] ^ 0x11));
            }
            std::filesystem::last_write_time(game / "Assets" / "grande.bin", when + std::chrono::seconds(7));
            check(project::extractPackFolder(sums_pack, game, pack_id, {}, &error, 0, 0, &how) &&
                      how.unpacked == big.size() + small.size() && readAll(game / "Assets" / "grande.bin") == big &&
                      readAll(game / "Assets" / "config.ini") == small && std::filesystem::is_regular_file(game / "Assets" / "vacio.dat") &&
                      project::checkPackFolder(game, pack_id, project::PackCheck::Full).repair.empty(),
                  "actualizar: lo que alguien toco se vuelve a sacar (y un archivo donde habia una carpeta)");
            bool again = project::extractPackFolder(sums_pack, game, pack_id, {}, &error, 0, 0, &how) && how.unpacked == 0;
            how.keep = false;
            again = again && project::extractPackFolder(sums_pack, game, pack_id, {}, &error, 0, 0, &how);
            check(again && how.unpacked == big.size() + small.size(), "actualizar: sin aprovechar nada, entera");
        }
        // Sin manifiesto (descomprimida por una version de antes): entera otra
        // vez; con verify_assets=none solo cuenta el id, como antes.
        std::filesystem::remove(game / ".crpack_manifest");
        check(project::checkPackFolder(game, pack_id, project::PackCheck::Quick).full, "carpeta: sin manifiesto, entera");
        check(!project::checkPackFolder(game, pack_id, project::PackCheck::None).full, "carpeta: none solo mira el id");
        check(project::packCheckFromText("none") == project::PackCheck::None &&
                  project::packCheckFromText("") == project::PackCheck::Quick &&
                  project::packCheckFromText("full") == project::PackCheck::Full,
              "verify_assets de game.ini");
    }

    // --- Modo directo (3.1): el paquete montado en la carpeta del juego y
    // leido en su sitio con la capa virtual (vfs), sin descomprimirlo ---
    {
        const std::filesystem::path dir = root / "directo";
        const std::filesystem::path in = dir / "src";
        std::filesystem::create_directories(in / "Assets" / "Sub");
        std::string big((5u << 19) + 321, '\0');  // 2.5 MiB y algo: por trozos (mas que kWholeReadLimit)
        std::mt19937 gen(5);
        for (char& c : big) c = static_cast<char>(gen() % 11);
        std::string lines;
        for (int i = 0; i < 400; ++i) lines += "linea " + std::to_string(i) + "\r\n";
        std::ofstream(in / "Assets" / "Sub" / "grande.bin", std::ios::binary) << big;
        std::ofstream(in / "Assets" / "Texto.TXT", std::ios::binary) << lines;
        std::ofstream(in / "Assets" / "vacio.dat", std::ios::binary);
        std::ofstream(in / "Juego.crproj", std::ios::binary) << "{\"name\": \"Juego\"}";
        const std::vector<project::PackInput> files = {
            {in / "Assets" / "Sub" / "grande.bin", "Assets/Sub/grande.bin"},
            {in / "Assets" / "Texto.TXT", "Assets/Texto.TXT"},
            {in / "Assets" / "vacio.dat", "Assets/vacio.dat"},
            {in / "Juego.crproj", "Juego.crproj"},
        };
        const std::filesystem::path pack = dir / "Juego.crpack";
        check(project::writePack(pack, files, 3, {}, &error), "directo: escribe el paquete");
        const std::string id = project::packId(pack);
        const std::filesystem::path game = dir / "Juego";  // la carpeta del juego (aun no existe)
        std::shared_ptr<project::PackArchive> archive = project::PackArchive::open(pack, 0, 0, &error);
        std::shared_ptr<project::PackMount> mount = archive ? project::PackMount::create(archive, game, id, &error) : nullptr;
        check(archive && archive->hasSums() && mount && vfs::mount(game, mount), "directo: abre y monta el paquete");
        if (mount) {
            const std::filesystem::path text_file = game / "Assets" / "Texto.TXT";
            const std::filesystem::path big_file = game / "Assets" / "Sub" / "grande.bin";
            check(vfs::exists(text_file) && vfs::is_regular_file(big_file) && vfs::is_directory(game / "Assets" / "Sub") &&
                      vfs::is_directory(game) && vfs::file_size(big_file) == big.size() &&
                      vfs::file_size(game / "Assets" / "vacio.dat") == 0 && vfs::packed(text_file) &&
                      vfs::is_empty(game / "Assets" / "vacio.dat") && !vfs::is_empty(game / "Assets"),
                  "directo: existe, tamanos y carpetas salen del paquete");
            check(!std::filesystem::exists(game / "Assets") && std::filesystem::exists(game / ".crpack_direct") &&
                      !std::filesystem::exists(game / ".crpack_id"),
                  "directo: no descomprime nada (solo .crpack_direct)");
            std::string text;
            std::vector<char> empty_bytes;
            check(vfs::readFile(text_file, text) && text == lines && vfs::readFile(game / "Assets" / "vacio.dat", empty_bytes) &&
                      empty_bytes.empty(),
                  "directo: un archivo entero (readFile) y uno vacio");
            {
                vfs::ifstream file(big_file, std::ios::binary);
                const std::string got((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
                check(file.is_open() && got == big, "directo: uno grande por trozos (vfs::ifstream)");
            }
            {
                // Una cabecera, el final y otra vez atras (como un cargador que salta).
                vfs::ifstream file(big_file, std::ios::binary);
                file.seekg(0, std::ios::end);
                const auto size = static_cast<std::size_t>(file.tellg());
                char probe[64];
                file.seekg(static_cast<std::streamoff>(big.size() - 100));
                file.read(probe, 64);
                const bool tail_ok = file && std::memcmp(probe, big.data() + big.size() - 100, 64) == 0;
                file.seekg(1000);
                file.read(probe, 64);
                const bool back_ok = file && std::memcmp(probe, big.data() + 1000, 64) == 0;
                file.seekg(static_cast<std::streamoff>(big.size() - 10));
                file.read(probe, 64);
                const bool short_ok = file.gcount() == 10 && file.eof();
                check(size == big.size() && tail_ok && back_ok && short_ok, "directo: buscar hacia delante y hacia atras");
            }
            {
                // Sin std::ios::binary: como std::ifstream (en Windows, \r\n -> \n).
                vfs::ifstream file(text_file);
                std::string line;
                int count = 0;
                bool clean = true;
                while (std::getline(file, line)) {
                    ++count;
                    if (!line.empty() && line.back() == '\r') clean = false;
                }
#if defined(_WIN32)
                check(count == 400 && clean, "directo: modo texto como std::ifstream");
#else
                check(count == 400 && !clean, "directo: modo texto como std::ifstream");
#endif
            }
#if defined(_WIN32)
            check(vfs::exists(game / "assets" / "texto.txt") && vfs::is_directory(game / "ASSETS" / "sub"),
                  "directo: sin distinguir mayusculas, como el disco de Windows");
#endif
            // Lo del disco en la misma carpeta (lo que el juego escribe en marcha).
            std::filesystem::create_directories(game / "Assets");
            std::ofstream(game / "Assets" / "suelto.txt", std::ios::binary) << "del disco";
            std::string loose;
            check(vfs::readFile(game / "Assets" / "suelto.txt", loose) && loose == "del disco" &&
                      !vfs::packed(game / "Assets" / "suelto.txt"),
                  "directo: lo que no esta en el paquete sale del disco");
            std::set<std::string> names;
            for (const vfs::directory_entry& e : vfs::directory_iterator(game / "Assets")) {
                const std::u8string name = e.path().filename().u8string();
                names.insert(std::string(name.begin(), name.end()));
            }
            check(names == std::set<std::string>{"Sub", "Texto.TXT", "vacio.dat", "suelto.txt"},
                  "directo: directory_iterator junta paquete y disco");
            std::multiset<std::string> walked;
            for (const vfs::directory_entry& e : vfs::recursive_directory_iterator(game)) {
                if (!e.is_regular_file()) continue;
                const std::u8string rel = e.path().lexically_relative(game).generic_u8string();
                walked.insert(std::string(rel.begin(), rel.end()));
            }
            check(walked.count("Juego.crproj") == 1 && walked.count("Assets/Sub/grande.bin") == 1 &&
                      walked.count("Assets/Texto.TXT") == 1 && walked.count("Assets/vacio.dat") == 1 &&
                      walked.count("Assets/suelto.txt") == 1,
                  "directo: recursive_directory_iterator, cada archivo una vez");
            // Un archivo que falta: como std::ifstream / std::filesystem.
            {
                const std::filesystem::path missing = game / "Assets" / "falta.png";
                vfs::ifstream file(missing, std::ios::binary);
                std::error_code ec;
                const auto size = vfs::file_size(missing, ec);
                std::string none;
                std::string why;
                check(!file.is_open() && !file && !vfs::exists(missing) && !vfs::readFile(missing, none, &why) && ec &&
                          size == static_cast<std::uintmax_t>(-1) && vfs::localPath(missing).empty(),
                      "directo: un archivo que falta no existe ni se abre");
            }
            // Rutas con "..": se normalizan; las que salen de la carpeta no
            // ven el paquete (y nunca salen de el).
            check(vfs::exists(game / "Assets" / "Sub" / ".." / "Texto.TXT") &&
                      !vfs::exists(game / ".." / "Assets" / "Texto.TXT") &&
                      !vfs::packed(game / "Assets" / ".." / ".." / "Juego.crpack") &&
                      vfs::exists(game / "Assets" / ".." / ".." / "Juego.crpack"),
                  "directo: rutas con .. dentro y fuera de la carpeta");
            // localPath: un archivo de verdad (para lo que solo acepta rutas),
            // sacado verificado y apuntado en el manifiesto.
            const std::filesystem::path real = vfs::localPath(big_file, &error);
            check(!real.empty() && readAll(real) == big && mount->localFiles() == 1 &&
                      std::filesystem::exists(game / ".crpack_manifest") &&
                      vfs::localPath(game / "Assets" / "suelto.txt") == game / "Assets" / "suelto.txt",
                  "directo: localPath saca el archivo verificado (y deja los del disco)");
            // Muchos hilos a la vez: enteros, por trozos, saltando y sacando a disco.
            {
                std::atomic<int> wrong{0};
                std::vector<std::thread> threads;
                for (int t = 0; t < 8; ++t) {
                    threads.emplace_back([&, t] {
                        std::mt19937 local_gen(100 + t);
                        for (int i = 0; i < 60; ++i) {
                            switch (local_gen() % 4) {
                            case 0: {
                                std::string got;
                                if (!vfs::readFile(text_file, got) || got != lines) ++wrong;
                                break;
                            }
                            case 1: {
                                vfs::ifstream file(big_file, std::ios::binary);
                                const std::size_t at = local_gen() % (big.size() - 4096);
                                file.seekg(static_cast<std::streamoff>(at));
                                char chunk[4096];
                                file.read(chunk, sizeof(chunk));
                                if (!file || std::memcmp(chunk, big.data() + at, sizeof(chunk)) != 0) ++wrong;
                                break;
                            }
                            case 2: {
                                std::vector<std::uint8_t> got;
                                if (!vfs::readFile(big_file, got) || got.size() != big.size() ||
                                    std::memcmp(got.data(), big.data(), big.size()) != 0)
                                    ++wrong;
                                break;
                            }
                            default: {
                                const std::filesystem::path p = vfs::localPath(text_file);
                                if (p.empty() || readAll(p) != lines || vfs::file_size(text_file) != lines.size()) ++wrong;
                                break;
                            }
                            }
                        }
                    });
                }
                for (std::thread& th : threads) th.join();
                check(wrong == 0 && mount->failures() == 0, "directo: lecturas desde 8 hilos a la vez");
            }
            // Desmontado: la carpeta es solo lo que hay en disco.
            check(vfs::unmount(game) && vfs::mountCount() == 0 && !vfs::exists(game / "Juego.crproj") &&
                      vfs::exists(game / "Assets" / "suelto.txt"),
                  "directo: desmontar");
            // Otro arranque con el mismo paquete: lo sacado se reutiliza.
            mount.reset();
            std::shared_ptr<project::PackMount> again = project::PackMount::create(archive, game, id, &error);
            check(again && again->localFiles() == 2 && std::filesystem::exists(game / "Assets" / "suelto.txt"),
                  "directo: el siguiente arranque reutiliza lo sacado a disco");
            // Un paquete nuevo: la carpeta se aparta (y se borra en segundo plano), menos lo
            // sacado a disco que el nuevo lleva igual.
            const auto big_time = std::filesystem::last_write_time(big_file);
            {
                std::ofstream(text_file, std::ios::binary | std::ios::app) << "tocado";
            }
            again = project::PackMount::create(archive, game, id + "-otro", &error);
            check(again && again->localFiles() == 1 && readAll(big_file) == big && std::filesystem::last_write_time(big_file) == big_time &&
                      !std::filesystem::exists(text_file) && !std::filesystem::exists(game / "Assets" / "suelto.txt") &&
                      readAll(game / ".crpack_direct").rfind(id + "-otro", 0) == 0,
                  "directo: un paquete nuevo se queda lo sacado que sigue igual, y nada mas");
            {
                const std::filesystem::path changed = dir / "Cambiado.crpack";
                std::vector<project::PackInput> other = files;
                other[0].source = in / "Assets" / "Texto.TXT";  // (otro contenido en Assets/Sub/grande.bin)
                check(project::writePack(changed, other, 3, {}, &error), "directo: otra version del paquete");
                std::shared_ptr<project::PackArchive> next = project::PackArchive::open(changed, 0, 0, &error);
                again = next ? project::PackMount::create(next, game, project::packId(changed), &error) : nullptr;
                check(again && again->localFiles() == 0 && !std::filesystem::exists(big_file),
                      "directo: lo que cambia en el paquete nuevo no se reutiliza");
            }
            // Lo que los scripts abren por su cuenta (pack_loose=).
            {
                const std::vector<std::string> list = project::packLooseFromText(" Assets/Sub/ ;; *.dat;Datos\\uno.txt ");
                check(list == std::vector<std::string>{"Sub", "*.dat", "Datos/uno.txt"}, "sueltos: la lista de game.ini");
                check(project::packLooseMatches(list, "Assets/Sub/grande.bin") && project::packLooseMatches(list, "Assets/vacio.dat") &&
                          project::packLooseMatches(list, "Assets/Otra/b.dat") && project::packLooseMatches(list, "Assets/Datos/uno.txt") &&
                          !project::packLooseMatches(list, "Assets/Subir/a.bin") && !project::packLooseMatches(list, "Assets/b.data") &&
                          !project::packLooseMatches(list, "Juego.crproj") && !project::packLooseMatches(list, "Assets/Datos/uno.txt2") &&
                          !project::packLooseMatches({}, "Assets/a") && project::packLooseMatches({"*"}, "Assets/a/b"),
                      "sueltos: archivo, carpeta y comodin");
                check(project::packLooseMatches({"M/*/x*.bin"}, "Assets/M/a/b/x1.bin") && !project::packLooseMatches({"M/*/x*.bin"}, "Assets/M/x1.bin") &&
                          project::packLooseMatches({"a*b*c"}, "Assets/aXbYbZc") && !project::packLooseMatches({"a*b*c"}, "Assets/aXcYb"),
                      "sueltos: comodines en medio");
#if defined(_WIN32)
                check(project::packLooseMatches({"SUB"}, "Assets/sub/grande.bin"), "sueltos: sin distinguir mayusculas");
#endif
                const std::filesystem::path place = dir / "Sueltos";
                again = project::PackMount::create(archive, place, id, &error);
                project::PackMount::Loose got;
                std::uint64_t last = 0;
                const auto progress = [&](std::uint64_t done, const std::string&) {
                    last = done;
                    return true;
                };
                check(again && again->extractLoose(list, progress, &got, &error) && got.files == 2 && got.bytes == big.size() &&
                          got.unpacked == big.size() && last == big.size() && readAll(place / "Assets" / "Sub" / "grande.bin") == big &&
                          std::filesystem::exists(place / "Assets" / "vacio.dat") && !std::filesystem::exists(place / "Assets" / "Texto.TXT"),
                      "sueltos: salen a disco esos y solo esos");
                check(again->localFiles() == 2 && again->extractLoose(list, {}, &got, &error) && got.files == 2 && got.unpacked == 0,
                      "sueltos: la segunda vez no saca nada");
                again = project::PackMount::create(archive, place, id, &error);
                std::filesystem::remove(place / "Assets" / "vacio.dat");
                check(again && again->extractLoose(list, {}, &got, &error) && got.unpacked == 0 &&
                          std::filesystem::exists(place / "Assets" / "vacio.dat"),
                      "sueltos: en otro arranque solo lo que falte");
                again = project::PackMount::create(archive, dir / "Cortado", id, &error);
                check(again && !again->extractLoose(list, [](std::uint64_t, const std::string&) { return false; }, &got, &error) &&
                          error == "Cancelado" && again->extractLoose(list, {}, &got, &error) &&
                          readAll(dir / "Cortado" / "Assets" / "Sub" / "grande.bin") == big,
                      "sueltos: cortado a medias, se sigue despues");
            }
            // Del modo directo al extraer: sin .crpack_id, la descomprime entera.
            check(project::checkPackFolder(game, id, project::PackCheck::Quick).full, "directo: el modo extraer la rehace entera");
            // Del modo extraer al directo: lo descomprimido se aparta.
            std::filesystem::path extracted = dir / "Extraido";
            check(project::extractPackFolder(pack, extracted, id, {}, &error), "directo: descomprimido (modo extraer)");
            std::shared_ptr<project::PackMount> from_extract = project::PackMount::create(archive, extracted, id, &error);
            check(from_extract && !std::filesystem::exists(extracted / ".crpack_id") &&
                      !std::filesystem::exists(extracted / "Assets"),
                  "directo: lo del modo extraer se aparta");
        }

        // Un paquete de antes de la 3.0 (sin sumas CRPX): se lee igual.
        {
            const std::string raw = readAll(pack);
            std::uint32_t count = 0;
            std::uint64_t index = 0;
            std::memcpy(&count, raw.data() + 8, 4);
            std::memcpy(&index, raw.data() + 12, 8);
            std::size_t index_end = static_cast<std::size_t>(index);
            for (std::uint32_t i = 0; i < count; ++i) {
                std::uint16_t len = 0;
                std::memcpy(&len, raw.data() + index_end, 2);
                index_end += 2 + len + 24;
            }
            const std::filesystem::path old = dir / "Antiguo.crpack";
            std::ofstream(old, std::ios::binary) << raw.substr(0, index_end);
            const std::filesystem::path old_game = dir / "JuegoAntiguo";
            std::shared_ptr<project::PackArchive> old_archive = project::PackArchive::open(old, 0, 0, &error);
            std::shared_ptr<project::PackMount> old_mount =
                old_archive ? project::PackMount::create(old_archive, old_game, project::packId(old), &error) : nullptr;
            std::string text;
            std::vector<char> bytes;
            check(old_archive && !old_archive->hasSums() && old_mount && vfs::mount(old_game, old_mount) &&
                      vfs::readFile(old_game / "Assets" / "Texto.TXT", text) && text == lines &&
                      vfs::readFile(old_game / "Assets" / "Sub" / "grande.bin", bytes) &&
                      std::string(bytes.begin(), bytes.end()) == big,
                  "directo: un paquete sin sumas (de antes) se lee igual");
            {
                vfs::ifstream file(old_game / "Assets" / "Sub" / "grande.bin", std::ios::binary);
                const std::string got((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
                check(got == big, "directo: y por trozos");
            }
            vfs::unmount(old_game);

            // Rutas con ".." o absolutas en el indice (con la suma final
            // rehecha, como lo haria alguien a proposito): no se monta.
#if defined(_WIN32)
            for (const char* evil : {"../../../vac.dat", "C:/Assets/va.dat", "/Assets/vaci.dat"}) {
#else
            for (const char* evil : {"../../../vac.dat", "/Assets/vaci.dat"}) {
#endif
                std::string bytes_evil = raw;
                const std::size_t at = bytes_evil.find("Assets/vacio.dat", static_cast<std::size_t>(index));
                bytes_evil.replace(at, 16, evil);
                const std::uint64_t sum = project::xxh64(bytes_evil.data() + index, bytes_evil.size() - 8 - index);
                std::memcpy(bytes_evil.data() + bytes_evil.size() - 8, &sum, 8);
                const std::filesystem::path evil_pack = dir / "Malo.crpack";
                std::ofstream(evil_pack, std::ios::binary | std::ios::trunc) << bytes_evil;
                std::string why;
                check(!project::PackArchive::open(evil_pack, 0, 0, &why) && !why.empty(),
                      (std::string("directo: no monta un paquete con la ruta ") + evil).c_str());
            }
        }

        // Un archivo danado: la lectura falla (no da basura), se apunta y el
        // siguiente arranque usa el modo extraer.
        {
            std::string raw = readAll(pack);
            std::vector<project::PackEntry> list;
            project::readPackIndex(pack, list, &error);
            for (const project::PackEntry& e : list) {
                if (e.path == "Assets/Sub/grande.bin" || e.path == "Assets/Texto.TXT") {
                    raw[static_cast<std::size_t>(e.offset + e.compressed / 2)] ^= 0x5A;
                }
            }
            const std::filesystem::path bad = dir / "Danado.crpack";
            std::ofstream(bad, std::ios::binary) << raw;
            const std::string bad_id = project::packId(bad);
            const std::filesystem::path bad_game = dir / "JuegoDanado";
            std::shared_ptr<project::PackArchive> bad_archive = project::PackArchive::open(bad, 0, 0, &error);
            std::shared_ptr<project::PackMount> bad_mount =
                bad_archive ? project::PackMount::create(bad_archive, bad_game, bad_id, &error) : nullptr;
            check(bad_mount && vfs::mount(bad_game, bad_mount), "danado: el indice esta bien, se monta");
            if (bad_mount) {
                check(project::choosePackMode(bad_archive.get(), "", bad_game, bad_id, nullptr) == project::PackMode::Direct,
                      "danado: antes de leer, modo directo");
                std::string text;
                const bool read_text = vfs::readFile(bad_game / "Assets" / "Texto.TXT", text);
                std::string got;
                {
                    vfs::ifstream file(bad_game / "Assets" / "Sub" / "grande.bin", std::ios::binary);
                    got.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
                }
                check(!read_text && got.size() < big.size() && bad_mount->failures() >= 2,
                      "danado: las lecturas fallan (entero y por trozos)");
                check(vfs::localPath(bad_game / "Assets" / "Texto.TXT").empty() &&
                          !std::filesystem::exists(bad_game / "Assets" / "Texto.TXT"),
                      "danado: tampoco se saca a disco");
                std::string reason;
                check(project::packFallbackActive(bad_game, bad_id) &&
                          project::choosePackMode(bad_archive.get(), "", bad_game, bad_id, &reason) == project::PackMode::Extract &&
                          !reason.empty(),
                      "danado: el siguiente arranque usa el modo extraer");
                std::printf("    (%s)\n", reason.c_str());
                check(project::choosePackMode(bad_archive.get(), "", bad_game, bad_id + "-nuevo", nullptr) ==
                          project::PackMode::Direct,
                      "danado: un paquete nuevo vuelve a probar el directo");
                // El modo extraer tambien lo ve (no deja archivos malos).
                check(!project::extractPackFolder(bad, dir / "JuegoDanadoExtraido", bad_id, {}, &error),
                      "danado: el modo extraer tambien lo detecta");
                // Con un aviso propio (el del juego): se llama con la ruta.
                std::atomic<int> calls{0};
                std::string first_path;
                bad_mount->setFailureHandler([&](const std::string& path, const std::string&) {
                    if (calls++ == 0) first_path = path;
                });
                std::string again;
                vfs::readFile(bad_game / "Assets" / "Texto.TXT", again);
                check(calls == 1 && first_path == "Assets/Texto.TXT", "danado: el aviso recibe la ruta del paquete");
                vfs::unmount(bad_game);
            }
        }

        // El modo: texto, game.ini y el ProjectSettings/CVars.json del paquete.
        {
            check(project::packModeFromText("Directo", project::PackMode::Extract) == project::PackMode::Direct &&
                      project::packModeFromText(" extract ", project::PackMode::Direct) == project::PackMode::Extract &&
                      project::packModeFromText("otro", project::PackMode::Extract) == project::PackMode::Extract,
                  "modo: directo/extraer como texto");
            std::filesystem::create_directories(in / "ProjectSettings");
            std::ofstream(in / "ProjectSettings" / "CVars.json", std::ios::binary) << "{\"pack.Mode\": \"extraer\"}";
            const std::filesystem::path settings_pack = dir / "Ajustes.crpack";
            check(project::writePack(settings_pack,
                                     {{in / "ProjectSettings" / "CVars.json", "ProjectSettings/CVars.json"},
                                      {in / "Juego.crproj", "Juego.crproj"}},
                                     3, {}, &error),
                  "modo: paquete con CVars.json");
            std::shared_ptr<project::PackArchive> settings = project::PackArchive::open(settings_pack, 0, 0, &error);
            std::string reason;
            const project::PackMode by_project =
                settings ? project::choosePackMode(settings.get(), "", dir / "JuegoAjustes", "x", &reason) : project::PackMode::Direct;
            check(by_project == project::PackMode::Extract, "modo: pack.Mode del proyecto (dentro del paquete)");
            check(settings && project::choosePackMode(settings.get(), "directo", dir / "JuegoAjustes", "x", &reason) ==
                                  project::PackMode::Direct,
                  "modo: pack_mode de game.ini manda sobre el proyecto");
            check(project::choosePackMode(nullptr, "extraer", dir / "JuegoAjustes", "x", nullptr) == project::PackMode::Extract,
                  "modo: pack_mode=extraer");
        }
        vfs::unmountAll();
    }

    // --- Revision 3.1: un .crbake dentro del paquete en modo directo. Las UV
    // de lightmap (trozos UVLY, detras de las paginas) se leen al abrirlo:
    // leidas luego por su posicion, cada pieza descomprimiria el archivo desde
    // el principio (va por trozos: mas que kWholeReadLimit) ---
    {
        const std::filesystem::path dir = root / "horneado";
        std::filesystem::create_directories(dir / "src");
        gfx::BakedLighting data;
        data.version = 4;
        gfx::LightmapSet& lm = data.lightmaps;
        lm.width = 512;
        lm.height = 512;
        lm.texels_per_meter = 10.0f;
        gfx::LightmapPage page;
        page.width = 512;
        page.height = 512;
        page.texels.resize(512 * 512 * 4);  // 2 MiB que no comprimen
        std::mt19937 baked_gen(11);
        for (std::uint16_t& t : page.texels) t = static_cast<std::uint16_t>(baked_gen());
        lm.pages.push_back(page);
        lighting::BakedLightingExtras extras;
        std::vector<std::shared_ptr<lighting::LightmapUvLayout>> layouts;
        for (int part = 0; part < 6; ++part) {
            auto layout = std::make_shared<lighting::LightmapUvLayout>();
            layout->source_vertices = 4;
            layout->source_indices = 6;
            layout->uv = {0x00010002u + static_cast<std::uint32_t>(part), 0x00030004u, lighting::kLightmapUvNone, 0x7fff7fffu};
            layout->layout_hash = 0x100u + static_cast<std::uint64_t>(part);
            layouts.push_back(layout);
            extras.layouts.push_back(lighting::BakedLightingExtras::Layout{Uuid{7, 8}, part, layout});
        }
        const std::filesystem::path baked_src = dir / "src" / "Escena.crbake";
        check(lighting::saveBakedLighting(baked_src, data, gfx::LightingMode::Baked, &error, &extras),
              "horneado: se guarda un .crbake con 6 disposiciones");
        const std::filesystem::path baked_pack = dir / "Horneado.crpack";
        check(project::writePack(baked_pack, {{baked_src, "Assets/Escena.crbake"}}, 3, {}, &error), "horneado: paquete");
        std::shared_ptr<project::PackArchive> baked_archive = project::PackArchive::open(baked_pack, 0, 0, &error);
        const std::filesystem::path baked_game = dir / "Juego";
        std::shared_ptr<project::PackMount> baked_mount =
            baked_archive ? project::PackMount::create(baked_archive, baked_game, project::packId(baked_pack), &error) : nullptr;
        check(baked_mount && vfs::mount(baked_game, baked_mount), "horneado: montado en modo directo");
        if (baked_mount) {
            gfx::BakedLighting back;
            gfx::LightingMode mode = gfx::LightingMode::Realtime;
            lighting::LightmapUvSet uvs;
            const std::filesystem::path baked = baked_game / "Assets" / "Escena.crbake";
            check(vfs::packed(baked) && vfs::file_size(baked) > project::PackMount::kWholeReadLimit &&
                      lighting::loadBakedLighting(baked, back, mode, &error, &uvs) && back.lightmaps.pages.size() == 1 &&
                      back.lightmaps.pages[0].texels == page.texels && uvs.parts.size() == 6,
                  "horneado: se lee del paquete (por trozos)");
            bool read_at_open = true;
            bool same = true;
            for (int part = 0; part < 6; ++part) {
                const auto it = uvs.parts.find(lighting::LightmapUvPartKey{Uuid{7, 8}, part});
                if (it == uvs.parts.end() || !it->second.bytes) read_at_open = false;
                const auto got = uvs.load(Uuid{7, 8}, part);
                if (!got || lighting::encodeLightmapUvLayout(*got) !=
                                lighting::encodeLightmapUvLayout(*layouts[static_cast<std::size_t>(part)])) {
                    same = false;
                }
            }
            check(read_at_open && same,
                  "horneado: las UV de lightmap se leen al abrirlo (no una vez por pieza) y son las guardadas");
            vfs::unmount(baked_game);
            // Del disco (modo extraer, el editor): por su posicion, como antes.
            lighting::LightmapUvSet disk;
            const auto from_disk = lighting::loadBakedLighting(baked_src, back, mode, &error, &disk) && disk.parts.size() == 6 &&
                                   !disk.parts.begin()->second.bytes ? disk.load(Uuid{7, 8}, 3) : nullptr;
            check(from_disk && lighting::encodeLightmapUvLayout(*from_disk) == lighting::encodeLightmapUvLayout(*layouts[3]),
                  "horneado: del disco se siguen leyendo al cargar el modelo");
        }
    }

    std::filesystem::remove_all(root);
    std::printf("\n%d fallos\n", failures);
    return failures == 0 ? 0 : 1;
}
