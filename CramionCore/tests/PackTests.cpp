// Pruebas de los paquetes .crpack (escribir, leer el indice, descomprimir,
// detectar danos), en consola.
#include "CramionCore/asset/AssetDatabase.h"
#include "CramionCore/project/DataPack.h"
#include "CramionCore/project/Pack.h"
#include "asset/CrData.h"  // interna de CramionAssets (src/asset)

#include <CramionFX/asset/ModelCache.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>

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

    std::filesystem::remove_all(root);
    std::printf("\n%d fallos\n", failures);
    return failures == 0 ? 0 : 1;
}
