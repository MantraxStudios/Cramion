// El relieve de la isla de la plantilla "auto", de ida y vuelta entre el motor y
// los programas de Python que le cortan la carretera:
//
//   relieve genera base.bin             la isla sin carretera (generador del motor)
//   python ruta.py && python carretera.py
//   relieve guarda final.bin Isla.crterrain
//
// Cada .bin: dos enteros (lado de las alturas y de las capas), las alturas 0..1
// en float y las ocho capas en dos imagenes de cuatro bytes por punto.
#include <CramionCore/CramionCore.h>
#include <CramionCore/terrain/TerrainGenerator.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <utility>

using namespace cramion;

namespace {

int generate(const char* output) {
    terrain::GenSettings s;
    s.seed = 5;
    s.shape = static_cast<terrain::GenShape>(0);
    s.size = 2600.0f;
    s.height = 420.0f;
    s.resolution = 2049;
    s.splat_resolution = 2048;
    s.sea_level = 0.16f;
    s.mountains = 0.7f;
    s.ridges = 0.75f;
    s.hills = 0.5f;
    s.coast = 1.0f;
    s.erosion = 0.9f;
    s.rivers = 0;
    s.lakes = false;
    s.snow_line = 2.0f;
    s.beach_width = 5.0f;
    s.rock_slope = 40.0f;
    s.dry_grass = 0.45f;
    s.wet_shore = false;
    terrain::GenResult r;
    terrain::generateTerrain(s, r);
    const terrain::TerrainData& d = r.data;
    const std::uint32_t n = d.resolution(), m = d.splatResolution();
    std::ofstream f(output, std::ios::binary);
    f.write(reinterpret_cast<const char*>(&n), 4);
    f.write(reinterpret_cast<const char*>(&m), 4);
    f.write(reinterpret_cast<const char*>(d.heights().data()), std::streamsize(n) * n * 4);
    f.write(reinterpret_cast<const char*>(d.splat0().data()), std::streamsize(m) * m * 4);
    f.write(reinterpret_cast<const char*>(d.splat1().data()), std::streamsize(m) * m * 4);
    std::printf("%s: %u alturas y %u capas por lado\n", output, n, m);
    return f.good() ? 0 : 1;
}

int store(const char* input, const char* output) {
    std::ifstream f(input, std::ios::binary);
    std::uint32_t n = 0, m = 0;
    f.read(reinterpret_cast<char*>(&n), 4);
    f.read(reinterpret_cast<char*>(&m), 4);
    if (!f || n < 2 || n > 8193 || m < 1 || m > 8192) return std::fprintf(stderr, "%s no es un relieve\n", input), 1;
    terrain::TerrainData d;
    d.create(n, m, 0.0f);
    f.read(reinterpret_cast<char*>(d.heights().data()), std::streamsize(n) * n * 4);
    f.read(reinterpret_cast<char*>(d.splat0().data()), std::streamsize(m) * m * 4);
    f.read(reinterpret_cast<char*>(d.splat1().data()), std::streamsize(m) * m * 4);
    if (!f || !d.save(output)) return std::fprintf(stderr, "no se pudo pasar %s a %s\n", input, output), 1;
    std::printf("%s guardado\n", output);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "genera") == 0) return generate(argv[2]);
    if (argc == 4 && std::strcmp(argv[1], "guarda") == 0) return store(argv[2], argv[3]);
    std::fprintf(stderr, "uso: relieve genera base.bin | relieve guarda final.bin Isla.crterrain\n");
    return 2;
}
