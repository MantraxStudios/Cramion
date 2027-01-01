// Pruebas sin GPU del bloque LUZ: sondas de reflexion colocadas
// (CramionFX/vk/ReflectionProbeSet.h, CramionCore/lighting/ReflectionProbes.h)
// y el empaquetado de lo que lee lighting.frag (GpuLights). Peso y fundido de
// la caja, proyeccion de caja, eleccion de las sondas de cada frame, mezcla de
// las 2 que mas pesan, empaquetado std140, el archivo .crrefl (ida y vuelta,
// danados, version futura; v2 comprimido y v1 ya guardados), el componente
// (registro y escena guardada y vuelta a leer), la unica sonda del modo
// compatible, GpuLights tal como lo declaran los shaders (sus fuentes, en las
// dos variantes) con el sampler de las sondas colocadas de cada uno, los cubos
// que quedan tras hornear (podar o conservar los de las sondas que no estan en
// el mundo) y la API de los scripts (Graphics.reflectionProbes /
// bakeReflectionProbes con un host de prueba). Devuelve 0 si todo va.

#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/lighting/ProbeBaker.h"
#include "CramionCore/lighting/ReflectionProbes.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/Scripting.h"

#include <CramionFX/vk/GpuTypes.h>
#include <CramionFX/vk/ReflectionProbeSet.h>
#include <CramionFX/vk/SkinnedPass.h>

// windows.h (por Vulkan, en SkinnedPass.h) define near/far.
#undef near
#undef far

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace cramion;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("  FALLO: %s\n", what);
    }
}

bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }
bool nearVec(const Vec3& a, const Vec3& b, float eps = 1e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}

gfx::PlacedReflectionProbe box(std::uint64_t id, Vec3 center, Vec3 size, float blend = 1.0f, int priority = 0) {
    gfx::PlacedReflectionProbe p;
    p.id = gfx::PlacedProbeId{id, id * 7 + 1};
    p.position = center;
    p.box_min = center - size * 0.5f;
    p.box_max = center + size * 0.5f;
    p.blend_distance = blend;
    p.priority = priority;
    return p;
}

gfx::BakedReflectionCube cube(std::uint64_t id, std::uint32_t size, std::uint32_t mips, std::uint16_t seed) {
    gfx::BakedReflectionCube c;
    c.id = gfx::PlacedProbeId{id, id * 7 + 1};
    c.position = Vec3{1.0f, 2.0f, 3.0f};
    c.size = size;
    c.mips = mips;
    c.texels.resize(gfx::bakedCubeTexelCount(size, mips));
    for (std::size_t i = 0; i < c.texels.size(); ++i) c.texels[i] = static_cast<std::uint16_t>(seed + i * 31);
    return c;
}

void sizes() {
    std::printf("Tamanos del cubo horneado\n");
    // 128 px y 6 niveles (ReflectionProbe::kSize, kMips): 6 caras x 4 halfs.
    const std::size_t expected = 6u * 4u * (128u * 128u + 64u * 64u + 32u * 32u + 16u * 16u + 8u * 8u + 4u * 4u);
    check(gfx::bakedCubeTexelCount(128, 6) == expected, "halfs de un cubo de 128 px con 6 niveles");
    check(gfx::bakedCubeMipOffset(128, 0) == 0 && gfx::bakedCubeMipOffset(128, 1) == 6u * 4u * 128u * 128u &&
              gfx::bakedCubeMipOffset(128, 6) == expected,
          "donde empieza cada mip");
    gfx::BakedReflectionCube c = cube(1, 16, 3, 0);
    check(gfx::bakedCubeValid(c), "un cubo con su tamano vale");
    c.texels.pop_back();
    check(!gfx::bakedCubeValid(c), "con un half de menos, no");
    gfx::BakedReflectionCube empty;
    check(!gfx::bakedCubeValid(empty), "vacio, no");
}

void weights() {
    std::printf("Peso y fundido de la caja\n");
    const gfx::PlacedReflectionProbe p = box(1, Vec3{0.0f, 0.0f, 0.0f}, Vec3{10.0f, 4.0f, 10.0f}, 1.0f);
    check(near(gfx::placedProbeWeight(p, Vec3{0.0f, 0.0f, 0.0f}), 1.0f), "en el centro pesa 1");
    check(near(gfx::placedProbeWeight(p, Vec3{4.5f, 0.0f, 0.0f}), 0.5f), "a medio fundido de la cara pesa 0,5");
    check(near(gfx::placedProbeWeight(p, Vec3{0.0f, 1.75f, 0.0f}), 0.25f), "la cara mas cercana manda (techo)");
    check(gfx::placedProbeWeight(p, Vec3{5.01f, 0.0f, 0.0f}) == 0.0f, "fuera de la caja, 0");
    check(near(gfx::placedProbeWeight(p, Vec3{5.0f, 0.0f, 0.0f}), 0.0f), "en el borde, 0");
    const gfx::PlacedReflectionProbe hard = box(2, Vec3{0.0f, 0.0f, 0.0f}, Vec3{2.0f, 2.0f, 2.0f}, 0.0f);
    check(gfx::placedProbeWeight(hard, Vec3{0.99f, 0.0f, 0.0f}) == 1.0f && gfx::placedProbeWeight(hard, Vec3{1.01f, 0.0f, 0.0f}) == 0.0f,
          "sin fundido: 1 dentro, 0 fuera");
}

void projection() {
    std::printf("Proyeccion de caja (paralaje)\n");
    gfx::PlacedReflectionProbe p = box(1, Vec3{0.0f, 0.0f, 0.0f}, Vec3{10.0f, 10.0f, 10.0f});
    check(nearVec(gfx::boxProjectedDirection(p, Vec3{4.0f, 0.0f, 0.0f}, Vec3{1.0f, 0.0f, 0.0f}), Vec3{1.0f, 0.0f, 0.0f}),
          "hacia la pared de enfrente, la misma direccion");
    const Vec3 d = gfx::boxProjectedDirection(p, Vec3{0.0f, 0.0f, 4.0f}, Vec3{1.0f, 0.0f, 0.0f});
    check(nearVec(d, core::normalize(Vec3{5.0f, 0.0f, 4.0f})), "desde un lado: hacia el punto de la pared que ve");
    const Vec3 r = core::normalize(Vec3{1.0f, 1.0f, 0.0f});
    const Vec3 corner = gfx::boxProjectedDirection(p, Vec3{4.0f, 0.0f, 0.0f}, r);
    check(nearVec(corner, core::normalize(Vec3{5.0f, 1.0f, 0.0f})), "sale por la primera pared que cruza");
    // Desde el centro de la sonda la proyeccion no cambia nada.
    check(nearVec(gfx::boxProjectedDirection(p, Vec3{0.0f, 0.0f, 0.0f}, r), r), "desde el centro, sin cambio");
    // Componente casi nula: sin divisiones por cero.
    const Vec3 flat = gfx::boxProjectedDirection(p, Vec3{1.0f, 1.0f, 1.0f}, Vec3{0.0f, 0.0f, -1.0f});
    check(std::isfinite(flat.x) && std::isfinite(flat.y) && std::isfinite(flat.z) &&
              nearVec(flat, core::normalize(Vec3{1.0f, 1.0f, -5.0f})),
          "con componentes a cero, finita y correcta");
    p.box_projection = false;
    check(nearVec(gfx::boxProjectedDirection(p, Vec3{0.0f, 0.0f, 4.0f}, Vec3{1.0f, 0.0f, 0.0f}), Vec3{1.0f, 0.0f, 0.0f}),
          "sin proyeccion de caja, la direccion tal cual");
}

void selection() {
    std::printf("Eleccion de las sondas del frame\n");
    std::vector<gfx::PlacedReflectionProbe> probes;
    probes.push_back(box(1, Vec3{0.0f, 0.0f, 0.0f}, Vec3{40.0f, 10.0f, 40.0f}));         // edificio
    probes.push_back(box(2, Vec3{0.0f, 0.0f, 0.0f}, Vec3{6.0f, 3.0f, 6.0f}));            // habitacion
    probes.push_back(box(3, Vec3{100.0f, 0.0f, 0.0f}, Vec3{6.0f, 3.0f, 6.0f}));          // lejos
    probes.push_back(box(4, Vec3{0.0f, 0.0f, 10.0f}, Vec3{6.0f, 3.0f, 6.0f}, 1.0f, 5));  // prioritaria
    probes.push_back(box(5, Vec3{0.0f, 0.0f, 0.0f}, Vec3{2.0f, 2.0f, 2.0f}));            // sin hornear
    std::vector<gfx::PlacedProbeId> baked = {probes[3].id, probes[0].id, probes[1].id, probes[2].id};
    const auto all = gfx::selectPlacedProbes(probes, baked, Vec3{0.0f, 0.0f, 0.0f});
    check(all.size() == 4, "las horneadas entran; la que no tiene cubo, no");
    if (all.size() == 4) {
        check(all[0].probe == 3 && all[1].probe == 1 && all[2].probe == 2 && all[3].probe == 0,
              "orden de la GPU: prioridad, luego la caja mas pequena");
        check(all[0].layer == 0 && all[1].layer == 2 && all[3].layer == 1, "cada una con la capa de su horneado");
    }
    const auto two = gfx::selectPlacedProbes(probes, baked, Vec3{0.0f, 0.0f, 0.0f}, 2);
    check(two.size() == 2 && ((two[0].probe == 1 && two[1].probe == 0) || (two[0].probe == 0 && two[1].probe == 1)),
          "con tope, las mas cercanas a la camara (la lejana y la de al lado, fuera)");
    probes[1].intensity = 0.0f;
    probes[0].box_max.y = probes[0].box_min.y;  // caja plana
    const auto filtered = gfx::selectPlacedProbes(probes, baked, Vec3{0.0f, 0.0f, 0.0f});
    check(filtered.size() == 2, "sin intensidad o con la caja plana, fuera");
    check(gfx::selectPlacedProbes(probes, {}, Vec3{}).empty(), "sin horneados, ninguna");
    // Estable: mismo resultado en otro orden de entrada.
    std::vector<gfx::PlacedReflectionProbe> twins = {box(9, Vec3{}, Vec3{4.0f, 4.0f, 4.0f}), box(8, Vec3{}, Vec3{4.0f, 4.0f, 4.0f})};
    const auto ta = gfx::selectPlacedProbes(twins, {twins[0].id, twins[1].id}, Vec3{});
    std::swap(twins[0], twins[1]);
    const auto tb = gfx::selectPlacedProbes(twins, {twins[0].id, twins[1].id}, Vec3{});
    check(ta.size() == 2 && tb.size() == 2 && twins[tb[0].probe].id == twins[1 - ta[0].probe].id,
          "a igualdad, el orden lo decide el id (no baila entre frames)");
}

void blending() {
    std::printf("Mezcla de las 2 que mas pesan\n");
    // Ya en el orden de la GPU: habitacion (prioridad 1) y edificio.
    std::vector<gfx::PlacedReflectionProbe> ordered = {box(2, Vec3{}, Vec3{6.0f, 4.0f, 6.0f}, 1.0f, 1),
                                                       box(1, Vec3{}, Vec3{40.0f, 10.0f, 40.0f}, 2.0f, 0)};
    gfx::PlacedProbeBlend b = gfx::blendPlacedProbes(ordered, Vec3{0.0f, 0.0f, 0.0f});
    check(b.first == 0 && near(b.first_weight, 1.0f) && b.second_weight == 0.0f,
          "dentro de la habitacion manda ella sola (aunque el edificio tambien pese 1)");
    b = gfx::blendPlacedProbes(ordered, Vec3{2.5f, 0.0f, 0.0f});
    check(b.first == 0 && b.second == 1 && near(b.first_weight, 0.5f) && near(b.second_weight, 0.5f) &&
              near(b.total(), 1.0f),
          "en su borde de fundido, el edificio rellena lo que falta");
    b = gfx::blendPlacedProbes(ordered, Vec3{10.0f, 0.0f, 0.0f});
    check(b.first == 1 && b.second == -1 && near(b.first_weight, 1.0f), "fuera de la habitacion, solo el edificio");
    b = gfx::blendPlacedProbes(ordered, Vec3{19.5f, 0.0f, 0.0f});
    check(b.first == 1 && near(b.first_weight, 0.25f) && near(b.total(), 0.25f),
          "en el borde del edificio, el resto para la sonda de la camara");
    b = gfx::blendPlacedProbes(ordered, Vec3{30.0f, 0.0f, 0.0f});
    check(b.first == -1 && b.total() == 0.0f, "fuera de todas, nada");
    // Misma prioridad y una dentro de otra (habitacion en un edificio, la
    // pequena delante, como las ordena selectPlacedProbes): la habitacion
    // entra fundiendose en su borde. Antes mandaba la de mas peso y el
    // edificio (peso 1) tapaba todo el fundido: la habitacion salia de golpe.
    std::vector<gfx::PlacedReflectionProbe> nested = {box(5, Vec3{}, Vec3{6.0f, 4.0f, 6.0f}, 1.0f),
                                                      box(6, Vec3{}, Vec3{40.0f, 10.0f, 40.0f}, 2.0f)};
    b = gfx::blendPlacedProbes(nested, Vec3{2.75f, 0.0f, 0.0f});
    check(b.first == 0 && b.second == 1 && near(b.first_weight, 0.25f) && near(b.second_weight, 0.75f),
          "misma prioridad, una dentro de otra: la pequena se funde en su borde");
    float previous = 0.0f;
    bool continuous = true;
    for (int step = 0; step <= 40; ++step) {
        const float x = 3.0f - 0.05f * static_cast<float>(step);  // del borde de la habitacion hacia dentro
        const gfx::PlacedProbeBlend m = gfx::blendPlacedProbes(nested, Vec3{x, 0.0f, 0.0f});
        const float room = m.first == 0 ? m.first_weight : (m.second == 0 ? m.second_weight : 0.0f);
        if (room + 1e-4f < previous || room - previous > 0.06f || !near(m.total(), 1.0f)) continuous = false;
        previous = room;
    }
    check(continuous && near(previous, 1.0f), "el peso de la habitacion crece sin saltos y el total es 1");
    // Misma prioridad, dos que se solapan de lado: cada una con su peso.
    std::vector<gfx::PlacedReflectionProbe> same = {box(3, Vec3{-2.0f, 0.0f, 0.0f}, Vec3{6.0f, 4.0f, 6.0f}, 2.0f),
                                                    box(4, Vec3{2.0f, 0.0f, 0.0f}, Vec3{6.0f, 4.0f, 6.0f}, 2.0f)};
    b = gfx::blendPlacedProbes(same, Vec3{0.5f, 0.0f, 0.0f});
    check(b.first == 0 && b.second == 1 && near(b.first_weight, 0.25f) && near(b.second_weight, 0.75f),
          "a igual prioridad, de lado: cada una con su peso");
    b = gfx::blendPlacedProbes(same, Vec3{0.0f, 0.0f, 0.0f});
    check(b.first == 0 && near(b.first_weight, 0.5f) && near(b.second_weight, 0.5f), "en medio, mitad y mitad");
    // Tres: la primera pesa poco, de las otras rellena la que mas pesa.
    std::vector<gfx::PlacedReflectionProbe> three = {box(7, Vec3{-2.0f, 0.0f, 0.0f}, Vec3{6.0f, 4.0f, 6.0f}, 2.0f, 1),
                                                     box(8, Vec3{3.0f, 0.0f, 0.0f}, Vec3{6.0f, 4.0f, 6.0f}, 2.0f),
                                                     box(9, Vec3{}, Vec3{40.0f, 10.0f, 40.0f}, 2.0f)};
    b = gfx::blendPlacedProbes(three, Vec3{0.5f, 0.0f, 0.0f});
    check(b.first == 0 && b.second == 2 && near(b.first_weight, 0.25f) && near(b.second_weight, 0.75f),
          "la segunda es la que mas pesa de las demas (no la siguiente de la lista)");
}

void packing() {
    std::printf("Empaquetado para la GPU (std140)\n");
    gfx::PlacedReflectionProbe p = box(1, Vec3{1.0f, 2.0f, 3.0f}, Vec3{4.0f, 6.0f, 8.0f}, 0.5f, -3);
    p.intensity = 1.5f;
    p.box_projection = false;
    const gfx::GpuPlacedProbe g = gfx::packPlacedProbe(p, 7, Vec3{1.0f, 2.5f, 3.0f});
    check(g.center_intensity.x == 1.0f && g.center_intensity.y == 2.5f && g.center_intensity.w == 1.5f,
          "centro (el del horneado) e intensidad");
    check(g.box_min_blend.x == -1.0f && g.box_min_blend.y == -1.0f && g.box_min_blend.z == -1.0f &&
              g.box_min_blend.w == 0.5f,
          "esquina menor y fundido");
    check(g.box_max_priority.x == 3.0f && g.box_max_priority.y == 5.0f && g.box_max_priority.z == 7.0f &&
              g.box_max_priority.w == -3.0f,
          "esquina mayor y prioridad");
    check(g.params.x == 7.0f && g.params.y == 0.0f, "capa y proyeccion de caja");
    // GpuLights: lo nuevo va al final, alineado a 16 (uvec4 y PlacedProbeGpu
    // en std140), sin mover nada de lo de antes.
    check(sizeof(gfx::GpuPlacedProbe) == 64, "PlacedProbeGpu: 64 bytes");
    check(offsetof(gfx::GpuLights, placed_info) ==
              offsetof(gfx::GpuLights, point_tiles) + sizeof(std::uint32_t) * gfx::kMaxLightTiles,
          "placed_info justo detras de point_tiles");
    check(offsetof(gfx::GpuLights, placed_info) % 16 == 0 && offsetof(gfx::GpuLights, placed) % 16 == 0 &&
              offsetof(gfx::GpuLights, placed) == offsetof(gfx::GpuLights, placed_info) + 16,
          "alineados a 16 como en std140");
    check(offsetof(gfx::GpuLights, air_volume) == offsetof(gfx::GpuLights, placed) + 64 * gfx::kMaxActivePlacedProbes &&
              offsetof(gfx::GpuLights, fog_color) == offsetof(gfx::GpuLights, air_volume) + 16 &&
              offsetof(gfx::GpuLights, plant_shadow) == offsetof(gfx::GpuLights, fog_color) + 16 &&
              offsetof(gfx::GpuLights, water_places) == offsetof(gfx::GpuLights, plant_shadow) + 6 * 16 &&
              offsetof(gfx::GpuLights, water_lost) == offsetof(gfx::GpuLights, water_places) + 9 * 16 &&
              sizeof(gfx::GpuLights) == offsetof(gfx::GpuLights, water_lost) + 3 * 16,
          "GpuLights termina en las sondas y, detras, lo del aire, la sombra de las plantas y el agua de los rayos");
    check(sizeof(gfx::GpuLights) <= 16384, "GpuLights cabe en el minimo de un uniform buffer (16 KB)");
    check(offsetof(gfx::GpuLights, probes) == 6 * 16 + 32 * 48 + 8 * 64, "lo de antes no se mueve (probes)");
    gfx::GpuLights fresh{};
    check(fresh.placed_info[0] == 0, "por defecto, ninguna sonda colocada (como antes)");
    check(sizeof(gfx::GpuGtaoPush) == 24, "push del GTAO: 24 bytes (de 128)");
}

void file() {
    std::printf("Archivo .crrefl\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_reflection_probe_tests";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    const std::filesystem::path scene = root / "Nivel.crscene";
    const std::filesystem::path path = lighting::reflectionProbesFile(scene);
    check(path.filename() == "Nivel.crrefl", "junto a la escena, con su nombre");

    std::vector<gfx::BakedReflectionCube> out = {cube(1, 16, 3, 100), cube(2, 8, 4, 7)};
    out[1].position = Vec3{-4.0f, 0.5f, 9.0f};
    std::string error;
    check(lighting::saveReflectionProbes(path, out, &error) && std::filesystem::exists(path), "guardar");
    check(!std::filesystem::exists(path.string() + ".tmp"), "sin el temporal");
    std::vector<gfx::BakedReflectionCube> back;
    check(lighting::loadReflectionProbes(path, back, &error), "leer");
    bool same = back.size() == out.size();
    for (std::size_t i = 0; same && i < back.size(); ++i) {
        same = back[i].id == out[i].id && back[i].size == out[i].size && back[i].mips == out[i].mips &&
               nearVec(back[i].position, out[i].position, 0.0f) && back[i].texels == out[i].texels;
    }
    check(same, "ida y vuelta: ids, posicion, tamano, mips y halfs iguales");

    // Danado: un byte de los halfs cambiado (FNV), cortado, version futura y magia mala.
    const auto bytes = [&] {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }();
    const auto write = [&](const std::string& data) {
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        o.write(data.data(), static_cast<std::streamsize>(data.size()));
    };
    std::string flipped = bytes;
    flipped[flipped.size() - 3] ^= 0x5A;
    write(flipped);
    check(!lighting::loadReflectionProbes(path, back, &error) && back.empty() &&
              error.find("danado") != std::string::npos,
          "un half cambiado: danado y sin cubos");
    write(bytes.substr(0, bytes.size() / 2));
    check(!lighting::loadReflectionProbes(path, back, &error) && back.empty(), "cortado: danado");
    std::string future = bytes;
    future[4] = 99;
    write(future);
    check(!lighting::loadReflectionProbes(path, back, &error), "version futura: se rechaza");
    std::string magic = bytes;
    magic[0] = 'X';
    write(magic);
    check(!lighting::loadReflectionProbes(path, back, &error), "magia mala: se rechaza");
    // Un recuento enorme no reserva memoria.
    std::string huge = bytes;
    huge[8] = '\xff';
    huge[9] = '\xff';
    huge[10] = '\xff';
    huge[11] = '\x7f';
    write(huge);
    check(!lighting::loadReflectionProbes(path, back, &error), "recuento absurdo: se rechaza");
    check(!lighting::loadReflectionProbes(root / "NoExiste.crrefl", back, &error), "sin archivo: false");

    // Los cubos que no valen no se guardan; sin ninguno, el archivo se borra.
    write(bytes);
    std::vector<gfx::BakedReflectionCube> bad = {cube(3, 8, 2, 1)};
    bad[0].texels.resize(5);
    bad.push_back(cube(0, 8, 2, 1));
    bad.back().id = gfx::PlacedProbeId{};
    check(lighting::saveReflectionProbes(path, bad, &error) && !std::filesystem::exists(path),
          "sin cubos validos, se borra el archivo");
    std::filesystem::remove_all(root, ec);
}

void component() {
    std::printf("Componente ReflectionProbeBox\n");
    lighting::registerLightingComponents();
    check(ecs::ComponentRegistry::instance().find("ReflectionProbeBox") != nullptr,
          "registrado con los de iluminacion");
    ecs::World world;
    ecs::Entity e = world.create("Sonda del salon");
    e.setWorldPosition(Vec3{3.0f, 1.5f, -2.0f});
    lighting::ReflectionProbeBox& p = e.add<lighting::ReflectionProbeBox>();
    p.size = Vec3{8.0f, 3.0f, 6.0f};
    p.blend_distance = 0.75f;
    p.priority = 4;
    p.intensity = 1.25f;
    p.box_projection = false;

    const gfx::PlacedReflectionProbe placed = lighting::placedProbeOf(p, e.uuid(), e.worldPosition());
    check(nearVec(placed.box_min, Vec3{-1.0f, 0.0f, -5.0f}) && nearVec(placed.box_max, Vec3{7.0f, 3.0f, 1.0f}),
          "la caja centrada en el objeto");
    check(placed.id == lighting::placedProbeId(e.uuid()) && placed.priority == 4 && !placed.box_projection,
          "id del objeto, prioridad y proyeccion");
    lighting::ReflectionProbeBox negative = p;
    negative.size = Vec3{-2.0f, 0.0f, 4.0f};
    const gfx::PlacedReflectionProbe fixed = lighting::placedProbeOf(negative, e.uuid(), Vec3{});
    check(fixed.box_max.x - fixed.box_min.x == 2.0f && fixed.box_max.y > fixed.box_min.y,
          "tamano negativo o cero: se arregla (nunca caja vacia)");

    const std::string json = ecs::serializeWorld(world);
    check(json.find("ReflectionProbeBox") != std::string::npos && json.find("blend_distance") != std::string::npos,
          "se guarda en la escena");
    ecs::World loaded;
    std::string error;
    check(ecs::deserializeWorld(loaded, json, &error), "y se vuelve a leer");
    ecs::Entity again = loaded.find(e.uuid());
    const lighting::ReflectionProbeBox* q = again.valid() ? again.tryGet<lighting::ReflectionProbeBox>() : nullptr;
    check(q != nullptr && nearVec(q->size, p.size) && near(q->blend_distance, 0.75f) && q->priority == 4 &&
              near(q->intensity, 1.25f) && !q->box_projection,
          "con todos sus campos");

    // Una escena de antes (sin el componente) sigue leyendose igual.
    ecs::World old_world;
    old_world.create("Suelo").setWorldPosition(Vec3{0.0f, -1.0f, 0.0f});
    ecs::World old_loaded;
    check(ecs::deserializeWorld(old_loaded, ecs::serializeWorld(old_world), &error) &&
              old_loaded.registry().view<lighting::ReflectionProbeBox>().size() == 0,
          "escena sin sondas: ninguna");
    // Campos que faltan (un archivo de otra version): los de por defecto.
    ecs::World partial;
    ecs::Entity bare = partial.create("Sonda");
    bare.add<lighting::ReflectionProbeBox>();
    std::string text = ecs::serializeWorld(partial);
    const std::size_t at = text.find("\"priority\"");
    if (at != std::string::npos) {
        const std::size_t end = text.find('\n', at);
        text.erase(at, end - at + 1);
    }
    ecs::World partial_loaded;
    check(ecs::deserializeWorld(partial_loaded, text, &error), "sin un campo se lee igual");
    ecs::Entity bare_again = partial_loaded.find(bare.uuid());
    const lighting::ReflectionProbeBox* r =
        bare_again.valid() ? bare_again.tryGet<lighting::ReflectionProbeBox>() : nullptr;
    check(r != nullptr && r->priority == 0 && r->box_projection && near(r->blend_distance, 1.0f),
          "y lo que falta queda por defecto");
}

// Modo compatible: una sola sonda por frame (pickSinglePlacedProbe), la que
// manda donde esta la camara o, fuera de todas, la mas cercana.
void single() {
    std::printf("Una sola sonda (modo compatible)\n");
    check(gfx::pickSinglePlacedProbe({}, Vec3{}) == -1, "sin sondas: -1");
    // Ya en el orden de la GPU: la habitacion (mas pequena) delante del edificio.
    const std::vector<gfx::PlacedReflectionProbe> ordered = {box(1, Vec3{0, 0, 0}, Vec3{4, 4, 4}),
                                                             box(2, Vec3{0, 0, 0}, Vec3{40, 10, 40})};
    check(gfx::pickSinglePlacedProbe(ordered, Vec3{0, 0, 0}) == 0, "dentro de la habitacion: la habitacion");
    check(gfx::pickSinglePlacedProbe(ordered, Vec3{10, 0, 0}) == 1, "en el edificio, fuera de la habitacion: el edificio");
    // En el fundido de la habitacion manda ella (la primera que pesa algo).
    check(gfx::pickSinglePlacedProbe(ordered, Vec3{1.8f, 0, 0}) == 0, "en el borde de la habitacion: la habitacion");
    // Fuera de todas: la mas cercana (aunque vaya detras en el orden).
    const std::vector<gfx::PlacedReflectionProbe> apart = {box(3, Vec3{-50, 0, 0}, Vec3{2, 2, 2}),
                                                           box(4, Vec3{30, 0, 0}, Vec3{20, 20, 20})};
    check(gfx::pickSinglePlacedProbe(apart, Vec3{0, 0, 0}) == 1, "fuera de todas: la mas cercana");
    check(gfx::pickSinglePlacedProbe(apart, Vec3{-48, 0, 0}) == 0, "y al acercarse a la otra, la otra");
}

// float -> half (normales, sin redondeo fino: basta para las pruebas).
std::uint16_t toHalf(float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = static_cast<int>((bits >> 23) & 0xFFu) - 127 + 15;
    if (exponent <= 0) return static_cast<std::uint16_t>(sign);
    return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent) << 10) | ((bits >> 13) & 0x3FFu));
}

// Un cubo de degradados suaves en half (lo que mejor comprime el .crrefl v2)
// con el alfa a 0, como los horneados.
gfx::BakedReflectionCube smoothCube(std::uint64_t id, std::uint32_t size, std::uint32_t mips) {
    gfx::BakedReflectionCube c = cube(id, size, mips, 0);
    for (std::size_t i = 0; i < c.texels.size(); i += 4) {
        const float t = static_cast<float>(i / 4) / static_cast<float>(c.texels.size() / 4);
        c.texels[i + 0] = toHalf(0.2f + t * 1.5f);
        c.texels[i + 1] = toHalf(0.3f + t * 0.7f);
        c.texels[i + 2] = toHalf(0.5f + t * 0.2f);
        c.texels[i + 3] = 0;
    }
    return c;
}

// Mas parecido a un horneado con texturas: el mip 0 con ruido de +-8 % por
// canal (ladrillos, hojas) y los demas cada vez mas suaves (el prefiltrado por
// rugosidad los emborrona); el alfa a 0.
gfx::BakedReflectionCube noisyCube(std::uint64_t id, std::uint32_t size, std::uint32_t mips) {
    gfx::BakedReflectionCube c = cube(id, size, mips, 0);
    std::uint32_t state = 12345u;
    const auto noise = [&state] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / static_cast<float>(1u << 24) * 2.0f - 1.0f;
    };
    for (std::uint32_t mip = 0; mip < mips; ++mip) {
        const std::size_t begin = gfx::bakedCubeMipOffset(size, mip);
        const std::size_t end = gfx::bakedCubeMipOffset(size, mip + 1);
        const float amount = 0.08f / static_cast<float>(1u << (2 * mip));
        for (std::size_t i = begin; i < end; i += 4) {
            const float t = static_cast<float>(i - begin) / static_cast<float>(end - begin);
            c.texels[i + 0] = toHalf((0.4f + t * 1.2f) * (1.0f + amount * noise()));
            c.texels[i + 1] = toHalf((0.35f + t * 0.6f) * (1.0f + amount * noise()));
            c.texels[i + 2] = toHalf((0.3f + t * 0.3f) * (1.0f + amount * noise()));
            c.texels[i + 3] = 0;
        }
    }
    return c;
}

// .crrefl v2: comprimido (zstd por planos de bytes) y sin comprimir; los v1
// ya guardados se siguen leyendo.
void compressedFile() {
    std::printf("Archivo .crrefl v2 (comprimido) y v1\n");
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_reflection_probe_tests_v2";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    const std::filesystem::path packed = root / "Comprimido.crrefl";
    const std::filesystem::path raw = root / "Crudo.crrefl";
    // Del tamano real: 128 px y 6 mips (~1 MB cada uno).
    const std::vector<gfx::BakedReflectionCube> out = {smoothCube(1, 128, 6), smoothCube(2, 128, 6)};
    std::string error;
    check(lighting::saveReflectionProbes(packed, out, &error), "guardar comprimido");
    check(lighting::saveReflectionProbes(raw, out, &error, /*compress=*/false), "guardar sin comprimir");
    const auto packed_size = std::filesystem::file_size(packed, ec);
    const auto raw_size = std::filesystem::file_size(raw, ec);
    std::printf("  2 cubos de 128 px: %llu bytes sin comprimir, %llu comprimidos (%.1f %%)\n",
                static_cast<unsigned long long>(raw_size), static_cast<unsigned long long>(packed_size),
                raw_size > 0 ? 100.0 * static_cast<double>(packed_size) / static_cast<double>(raw_size) : 0.0);
    check(packed_size > 0 && packed_size * 4 < raw_size, "comprimido: menos de la cuarta parte");
    const auto same = [&](const std::vector<gfx::BakedReflectionCube>& back) {
        bool ok = back.size() == out.size();
        for (std::size_t i = 0; ok && i < back.size(); ++i) {
            ok = back[i].id == out[i].id && back[i].size == out[i].size && back[i].mips == out[i].mips &&
                 nearVec(back[i].position, out[i].position, 0.0f) && back[i].texels == out[i].texels;
        }
        return ok;
    };
    std::vector<gfx::BakedReflectionCube> back;
    check(lighting::loadReflectionProbes(packed, back, &error) && same(back), "comprimido: ida y vuelta exacta");
    check(lighting::loadReflectionProbes(raw, back, &error) && same(back), "sin comprimir: ida y vuelta exacta");
    // Con ruido (texturas): comprime menos, pero sigue siendo menos y exacto.
    {
        const std::vector<gfx::BakedReflectionCube> rough = {noisyCube(3, 128, 6)};
        const std::filesystem::path noisy = root / "Ruido.crrefl";
        const std::filesystem::path noisy_raw = root / "RuidoCrudo.crrefl";
        check(lighting::saveReflectionProbes(noisy, rough, &error) &&
                  lighting::saveReflectionProbes(noisy_raw, rough, &error, /*compress=*/false),
              "guardar un cubo con ruido");
        const auto noisy_size = std::filesystem::file_size(noisy, ec);
        const auto noisy_raw_size = std::filesystem::file_size(noisy_raw, ec);
        std::printf("  1 cubo de 128 px con ruido: %llu bytes sin comprimir, %llu comprimidos (%.1f %%)\n",
                    static_cast<unsigned long long>(noisy_raw_size), static_cast<unsigned long long>(noisy_size),
                    noisy_raw_size > 0 ? 100.0 * static_cast<double>(noisy_size) / static_cast<double>(noisy_raw_size)
                                       : 0.0);
        check(noisy_size > 0 && noisy_size < noisy_raw_size, "con ruido: tambien ocupa menos");
        std::vector<gfx::BakedReflectionCube> rough_back;
        check(lighting::loadReflectionProbes(noisy, rough_back, &error) && rough_back.size() == 1 &&
                  rough_back[0].texels == rough[0].texels,
              "con ruido: ida y vuelta exacta");
    }
    // Ruido puro (nada que comprimir): se guarda tal cual (codec 0), no mas grande.
    {
        std::vector<gfx::BakedReflectionCube> random = {cube(5, 8, 2, 0)};
        std::uint32_t state = 777u;
        for (std::uint16_t& h : random[0].texels) {
            state = state * 1664525u + 1013904223u;
            h = static_cast<std::uint16_t>(state >> 16);
        }
        const std::filesystem::path path = root / "Aleatorio.crrefl";
        check(lighting::saveReflectionProbes(path, random, &error), "guardar ruido puro");
        std::ifstream in(path, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        std::uint32_t stored_codec = 99;
        if (bytes.size() >= 72) std::memcpy(&stored_codec, bytes.data() + 68, sizeof(stored_codec));
        std::vector<gfx::BakedReflectionCube> random_back;
        check(stored_codec == 0 && lighting::loadReflectionProbes(path, random_back, &error) &&
                  random_back.size() == 1 && random_back[0].texels == random[0].texels,
              "ruido puro: sin comprimir (codec 0) y exacto");
    }

    const auto read = [&](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const auto write = [&](const std::filesystem::path& p, const std::string& data) {
        std::ofstream o(p, std::ios::binary | std::ios::trunc);
        o.write(data.data(), static_cast<std::streamsize>(data.size()));
    };
    const std::string packed_bytes = read(packed);
    std::uint32_t version = 0;
    std::memcpy(&version, packed_bytes.data() + 4, sizeof(version));
    check(version == 2 && lighting::kReflectionProbesVersion == 2, "se escribe la version 2");

    // Danado dentro de lo comprimido (zstd o el FNV lo ven), y un tamano
    // guardado mayor que el archivo.
    std::string flipped = packed_bytes;
    flipped[packed_bytes.size() / 3] ^= 0x33;
    write(packed, flipped);
    check(!lighting::loadReflectionProbes(packed, back, &error) && back.empty(), "comprimido danado: se rechaza");
    // Primer cubo: 4 + 4*3 de cabecera, 16 de id, 12 de posicion, 4 + 4 de
    // lado y mips, 8 + 8 de halfs y FNV, 4 de codec y luego los bytes (u64).
    const std::size_t stored_at = 16 + 16 + 12 + 8 + 16 + 4;
    std::string huge = packed_bytes;
    const std::uint64_t absurd = 1ull << 40;
    std::memcpy(huge.data() + stored_at, &absurd, sizeof(absurd));
    write(packed, huge);
    check(!lighting::loadReflectionProbes(packed, back, &error) && back.empty(), "bytes guardados absurdos: se rechaza");
    // Uno que sumado a la posicion daria la vuelta (2^64 - 8): tambien.
    const std::uint64_t wraps = ~0ull - 8;
    std::memcpy(huge.data() + stored_at, &wraps, sizeof(wraps));
    write(packed, huge);
    check(!lighting::loadReflectionProbes(packed, back, &error) && back.empty(),
          "bytes guardados que dan la vuelta: se rechaza");
    std::string codec = packed_bytes;
    codec[stored_at - 4] = 7;
    write(packed, codec);
    check(!lighting::loadReflectionProbes(packed, back, &error), "codec desconocido: se rechaza");

    // Un .crrefl v1 (como los que guardo 2.8.0 antes de comprimir): se lee igual.
    {
        const gfx::BakedReflectionCube& c = out[0];
        std::string v1;
        const auto put = [&](const void* data, std::size_t size) {
            v1.append(static_cast<const char*>(data), size);
        };
        const std::uint32_t one = 1;
        const std::uint32_t count = 1;
        const std::uint32_t zero = 0;
        v1 += "CRRF";
        put(&one, 4);
        put(&count, 4);
        put(&zero, 4);
        put(&c.id.high, 8);
        put(&c.id.low, 8);
        put(&c.position.x, 4);
        put(&c.position.y, 4);
        put(&c.position.z, 4);
        put(&c.size, 4);
        put(&c.mips, 4);
        const std::uint64_t halfs = c.texels.size();
        put(&halfs, 8);
        std::uint64_t hash = 1469598103934665603ull;
        const auto* bytes = reinterpret_cast<const unsigned char*>(c.texels.data());
        for (std::size_t i = 0; i < c.texels.size() * 2; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
        put(&hash, 8);
        put(c.texels.data(), c.texels.size() * 2);
        const std::filesystem::path old = root / "Antiguo.crrefl";
        write(old, v1);
        check(lighting::loadReflectionProbes(old, back, &error) && back.size() == 1 && back[0].id == c.id &&
                  back[0].texels == c.texels && nearVec(back[0].position, c.position, 0.0f),
              "v1 ya guardado: se sigue leyendo");
        // Y al volver a guardarlo sale en v2.
        check(lighting::saveReflectionProbes(old, back, &error) && read(old).size() < v1.size() / 4,
              "al volver a guardarlo, v2 comprimido");
    }
    std::filesystem::remove_all(root, ec);
}

// --- GpuLights tal como lo declaran los shaders ---
// Se leen los fuentes de CramionFX/shaders (CRAMION_SHADER_DIR, CMake): el
// bloque `uniform LightBuffer { ... } lights;` de cada shader que lo declara,
// con y sin CRAMION_COMPAT, con los offsets std140 de cada campo, y que
// sampler usa placed_probes.glsl en cada variante. (Antes la prueba sumaba a
// mano los vec4 de un comentario: no leia ningun shader.)

#ifndef CRAMION_SHADER_DIR
#define CRAMION_SHADER_DIR ""
#endif

std::string readText(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// Sin comentarios (// y /* */, que conserva los saltos de linea).
std::string stripComments(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (text.compare(i, 2, "//") == 0) {
            while (i < text.size() && text[i] != '\n') ++i;
        } else if (text.compare(i, 2, "/*") == 0) {
            const std::size_t end = std::min(text.find("*/", i + 2), text.size());
            for (std::size_t k = i; k < end; ++k) {
                if (text[k] == '\n') out += '\n';
            }
            i = std::min(end + 2, text.size());
            out += ' ';
        } else {
            out += text[i++];
        }
    }
    return out;
}

std::string trim(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

// Las lineas que ve el compilador con o sin CRAMION_COMPAT (#ifdef, #ifndef,
// #if [!]defined(...), #else, #endif). Una condicion con otras macros deja
// sus ramas (aqui no hay ninguna en lo que se mira).
std::string activeLines(const std::string& text, bool compat) {
    struct Level {
        int state;  // 1 activa, 0 no, 2 no se sabe
        bool taken;
    };
    std::vector<Level> levels;
    std::string out;
    std::size_t begin = 0;
    while (begin < text.size()) {
        std::size_t end = text.find('\n', begin);
        if (end == std::string::npos) end = text.size();
        const std::string line = trim(text.substr(begin, end - begin));
        begin = end + 1;
        if (line.rfind("#if", 0) == 0) {
            int state = 2;
            if (line.find("CRAMION_COMPAT") != std::string::npos) {
                const bool negated = line.rfind("#ifndef", 0) == 0 || line.find('!') != std::string::npos;
                state = compat != negated ? 1 : 0;
            }
            levels.push_back(Level{state, state == 1});
            continue;
        }
        if (line.rfind("#elif", 0) == 0 || line.rfind("#else", 0) == 0) {
            if (!levels.empty()) {
                Level& level = levels.back();
                level.state = level.taken ? 0 : (level.state == 0 && line.rfind("#else", 0) == 0 ? 1 : 2);
                level.taken = level.taken || level.state == 1;
            }
            continue;
        }
        if (line.rfind("#endif", 0) == 0) {
            if (!levels.empty()) levels.pop_back();
            continue;
        }
        if (std::any_of(levels.begin(), levels.end(), [](const Level& l) { return l.state == 0; })) continue;
        out += line;
        out += '\n';
    }
    return out;
}

// Constantes enteras y structs del shader y de sus #include (todas las
// variantes: los cuerpos se filtran al usarlos).
struct GlslSource {
    std::map<std::string, long> constants;
    std::map<std::string, std::string> structs;  // nombre -> cuerpo
    std::vector<std::string> files;
};

void collectGlsl(const std::filesystem::path& file, GlslSource& out) {
    const std::string name = file.filename().string();
    if (std::find(out.files.begin(), out.files.end(), name) != out.files.end()) return;
    out.files.push_back(name);
    const std::string text = stripComments(readText(file));
    std::size_t begin = 0;
    while (begin < text.size()) {
        std::size_t end = text.find('\n', begin);
        if (end == std::string::npos) end = text.size();
        const std::string line = trim(text.substr(begin, end - begin));
        begin = end + 1;
        if (line.rfind("#include \"", 0) == 0) {
            const std::size_t quote = line.find('"', 10);
            const std::filesystem::path included =
                file.parent_path() / line.substr(10, quote == std::string::npos ? 0 : quote - 10);
            std::error_code ec;
            if (quote != std::string::npos && std::filesystem::is_regular_file(included, ec)) {
                collectGlsl(included, out);
            }
        }
        for (const char* prefix : {"const int ", "const uint "}) {
            const std::size_t length = std::strlen(prefix);
            const std::size_t equal = line.find('=');
            if (line.rfind(prefix, 0) != 0 || equal == std::string::npos || equal < length) continue;
            out.constants[trim(line.substr(length, equal - length))] = std::strtol(line.c_str() + equal + 1, nullptr, 10);
        }
    }
    for (std::size_t pos = text.find("struct "); pos != std::string::npos; pos = text.find("struct ", pos + 7)) {
        if (pos > 0 && (std::isalnum(static_cast<unsigned char>(text[pos - 1])) != 0 || text[pos - 1] == '_')) continue;
        const std::size_t open = text.find('{', pos);
        const std::size_t semicolon = text.find(';', pos);
        if (open == std::string::npos || (semicolon != std::string::npos && semicolon < open)) continue;
        const std::size_t close = text.find('}', open);
        if (close == std::string::npos) break;
        out.structs[trim(text.substr(pos + 7, open - pos - 7))] = text.substr(open + 1, close - open - 1);
    }
}

struct GlslField {
    std::string name;
    std::size_t offset = 0;
    std::size_t size = 0;
};

std::size_t roundUp(std::size_t value, std::size_t align) { return (value + align - 1) / align * align; }

bool std140Fields(const std::string& body, const GlslSource& source, bool compat, int depth,
                  std::vector<GlslField>& fields, std::size_t& end, std::size_t& max_align, std::string& error);

// Tamano y alineacion std140 de un tipo basico o de un struct del shader.
bool std140Type(const std::string& type, const GlslSource& source, bool compat, int depth, std::size_t& size,
                std::size_t& align, std::string& error) {
    struct Basic {
        const char* name;
        std::size_t size;
        std::size_t align;
    };
    static const Basic kBasics[] = {{"float", 4, 4},  {"int", 4, 4},    {"uint", 4, 4},   {"bool", 4, 4},
                                    {"vec2", 8, 8},   {"ivec2", 8, 8},  {"uvec2", 8, 8},  {"vec3", 12, 16},
                                    {"ivec3", 12, 16}, {"uvec3", 12, 16}, {"vec4", 16, 16}, {"ivec4", 16, 16},
                                    {"uvec4", 16, 16}, {"mat3", 48, 16}, {"mat4", 64, 16}};
    for (const Basic& b : kBasics) {
        if (type == b.name) {
            size = b.size;
            align = b.align;
            return true;
        }
    }
    const auto it = source.structs.find(type);
    if (it == source.structs.end() || depth > 8) {
        error = "tipo desconocido: " + type;
        return false;
    }
    std::vector<GlslField> members;
    std::size_t end = 0;
    std::size_t member_align = 0;
    if (!std140Fields(activeLines(it->second, compat), source, compat, depth + 1, members, end, member_align, error)) {
        return false;
    }
    align = roundUp(member_align, 16);  // std140: un struct se alinea como un vec4
    size = roundUp(end, align);
    return true;
}

// Los campos de un cuerpo "tipo nombre;" / "tipo nombre[N];" (N literal o
// constante del shader) con sus offsets std140.
bool std140Fields(const std::string& body, const GlslSource& source, bool compat, int depth,
                  std::vector<GlslField>& fields, std::size_t& end, std::size_t& max_align, std::string& error) {
    std::size_t offset = 0;
    max_align = 4;
    std::size_t begin = 0;
    for (std::size_t semicolon = body.find(';'); semicolon != std::string::npos;
         begin = semicolon + 1, semicolon = body.find(';', begin)) {
        const std::string declaration = trim(body.substr(begin, semicolon - begin));
        if (declaration.empty()) continue;
        const std::size_t space = declaration.find_first_of(" \t\r\n");
        if (space == std::string::npos || declaration.find_first_of(",#") != std::string::npos) {
            error = "no se entiende: " + declaration;
            return false;
        }
        const std::string type = declaration.substr(0, space);
        std::string name = trim(declaration.substr(space));
        std::size_t count = 0;
        const std::size_t bracket = name.find('[');
        if (bracket != std::string::npos) {
            const std::size_t close = name.find(']', bracket);
            const std::string n = trim(name.substr(bracket + 1, close == std::string::npos ? 0 : close - bracket - 1));
            name = trim(name.substr(0, bracket));
            const auto constant = source.constants.find(n);
            if (!n.empty() && std::isdigit(static_cast<unsigned char>(n[0])) != 0) {
                count = std::strtoul(n.c_str(), nullptr, 10);
            } else if (constant != source.constants.end()) {
                count = static_cast<std::size_t>(constant->second);
            }
            if (count == 0) {
                error = "tamano de array desconocido: " + declaration;
                return false;
            }
        }
        std::size_t size = 0;
        std::size_t align = 0;
        if (!std140Type(type, source, compat, depth, size, align, error)) return false;
        if (count > 0) {  // std140: cada elemento de un array, alineado como un vec4
            align = roundUp(align, 16);
            size = roundUp(size, 16) * count;
        }
        offset = roundUp(offset, align);
        fields.push_back(GlslField{name, offset, size});
        offset += size;
        max_align = std::max(max_align, align);
    }
    end = offset;
    return true;
}

// El cuerpo de `uniform LightBuffer { ... } lights;` en un texto ya filtrado.
std::string lightBufferBody(const std::string& text) {
    const std::size_t block = text.find("uniform LightBuffer");
    const std::size_t open = block == std::string::npos ? std::string::npos : text.find('{', block);
    const std::size_t close = open == std::string::npos ? std::string::npos : text.find('}', open);
    return close == std::string::npos ? std::string{} : text.substr(open + 1, close - open - 1);
}

struct CppLightField {
    const char* name;
    std::size_t offset;
    std::size_t size;
};
#define CRAMION_LIGHT_FIELD(f) CppLightField{#f, offsetof(gfx::GpuLights, f), sizeof(gfx::GpuLights::f)}

// Cada shader que declara LightBuffer (iluminacion, vidrio, agua, liquidos,
// volumetrica, rayos, shaders propios), en sus dos variantes: cada campo en
// el offset y con el tamano del de GpuLights. El vidrio, el agua y la
// iluminacion llegan hasta las sondas colocadas tambien en el modo compatible.
void shaderLightLayout() {
    std::printf("GpuLights tal como lo declaran los shaders (std140, con y sin CRAMION_COMPAT)\n");
    const CppLightField cpp[] = {
        CRAMION_LIGHT_FIELD(sun_direction_intensity),
        CRAMION_LIGHT_FIELD(sun_color_ambient),
        CRAMION_LIGHT_FIELD(ambient_color),
        CRAMION_LIGHT_FIELD(sky_sun),
        CRAMION_LIGHT_FIELD(sky_moon),
        CppLightField{"counts", offsetof(gfx::GpuLights, point_count), 4 * sizeof(std::int32_t)},
        CRAMION_LIGHT_FIELD(points),
        CRAMION_LIGHT_FIELD(spots),
        CRAMION_LIGHT_FIELD(probes),
        CRAMION_LIGHT_FIELD(clouds),
        CRAMION_LIGHT_FIELD(environment),
        CRAMION_LIGHT_FIELD(rain),
        CRAMION_LIGHT_FIELD(flood),
        CRAMION_LIGHT_FIELD(cloud_shadow),
        CRAMION_LIGHT_FIELD(rt_shadows),
        CRAMION_LIGHT_FIELD(sky_map),
        CRAMION_LIGHT_FIELD(sky_map_depth),
        CRAMION_LIGHT_FIELD(probe_trust),
        CRAMION_LIGHT_FIELD(sky_tint),
        CRAMION_LIGHT_FIELD(fog_range),
        CRAMION_LIGHT_FIELD(light_tiles),
        CRAMION_LIGHT_FIELD(point_tiles),
        CRAMION_LIGHT_FIELD(placed_info),
        CRAMION_LIGHT_FIELD(placed),
        CRAMION_LIGHT_FIELD(air_volume),
        CRAMION_LIGHT_FIELD(fog_color),
        CRAMION_LIGHT_FIELD(plant_shadow),
        CRAMION_LIGHT_FIELD(water_places),
        CRAMION_LIGHT_FIELD(water_lost),
        CRAMION_LIGHT_FIELD(water_deep),
        CRAMION_LIGHT_FIELD(water_shallow),
    };
    check(offsetof(gfx::GpuLights, gi_enabled) == offsetof(gfx::GpuLights, point_count) + 3 * sizeof(std::int32_t),
          "counts (ivec4): los cuatro int seguidos en C++");
    check(sizeof(gfx::GpuLights) <= 16384, "GpuLights cabe en el minimo de un UBO (16 KB, tambien en el movil)");

    const std::filesystem::path dir = CRAMION_SHADER_DIR;
    std::error_code ec;
    const bool found = !dir.empty() && std::filesystem::is_directory(dir, ec);
    check(found, "se encuentran los fuentes de los shaders (CRAMION_SHADER_DIR)");
    if (!found) return;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        const std::string ext = entry.path().extension().string();
        if (ext != ".frag" && ext != ".vert" && ext != ".comp" && ext != ".glsl" && ext != ".rgen" &&
            ext != ".rmiss" && ext != ".rahit" && ext != ".rchit" && ext != ".mesh" && ext != ".task") {
            continue;
        }
        if (readText(entry.path()).find("uniform LightBuffer") != std::string::npos) files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());

    int key_variants = 0;
    for (const std::filesystem::path& file : files) {
        GlslSource source;
        collectGlsl(file, source);
        const std::string text = stripComments(readText(file));
        const std::string name = file.filename().string();
        for (const bool compat : {false, true}) {
            const std::string variant = name + (compat ? " (compatible)" : " (Vulkan 1.3)");
            const std::string body = lightBufferBody(activeLines(text, compat));
            std::vector<GlslField> fields;
            std::size_t end = 0;
            std::size_t align = 0;
            std::string error = body.empty() ? "sin bloque LightBuffer" : "";
            bool ok = !body.empty() && std140Fields(body, source, compat, 0, fields, end, align, error) &&
                      !fields.empty();
            for (const GlslField& f : fields) {
                const CppLightField* match = nullptr;
                for (const CppLightField& c : cpp) {
                    if (f.name == c.name) match = &c;
                }
                if (match == nullptr || match->offset != f.offset || match->size != f.size) {
                    ok = false;
                    const std::string expected = match == nullptr ? std::string("no existe")
                                                                  : std::to_string(match->offset) + " (" +
                                                                        std::to_string(match->size) + " bytes)";
                    std::printf("    %s: %s en %zu (%zu bytes); en GpuLights %s\n", variant.c_str(), f.name.c_str(),
                                f.offset, f.size, expected.c_str());
                }
            }
            if (!error.empty()) std::printf("    %s: %s\n", variant.c_str(), error.c_str());
            check(ok, ("LightBuffer de " + variant + ": cada campo en el offset y con el tamano de GpuLights").c_str());
            // Las sondas colocadas y, detras, lo del aire (solo lo lee la iluminacion).
            const bool placed = ok && std::any_of(fields.begin(), fields.end(),
                                                  [](const GlslField& f) { return f.name == "placed"; });
            if (placed) {
                const std::string& last = fields.back().name;
                check(end == (last == "water_shallow"  ? sizeof(gfx::GpuLights)  // (solo los rayos)
                              : last == "plant_shadow" ? offsetof(gfx::GpuLights, water_places)
                              : last == "fog_color"  ? offsetof(gfx::GpuLights, plant_shadow)
                                                     : offsetof(gfx::GpuLights, air_volume)),
                      (variant + ": llega justo al final de las sondas o de GpuLights").c_str());
            }
            if (name == "glass.frag" || name == "water.frag" || name == "lighting_body.glsl") {
                check(placed, (variant + ": declara placed_info y placed[] (las sondas colocadas)").c_str());
                ++key_variants;
            }
        }
    }
    check(files.size() >= 3 && key_variants == 6,
          "se leen los shaders con LightBuffer (al menos la iluminacion, el vidrio y el agua)");
}

// Que sampler lee placed_probes.glsl en cada variante. Sin PLACED_PROBE_ARRAY
// ni PLACED_PROBE_SINGLE el shader compila igual pero no refleja ninguna
// sonda (placedProbeReflection devuelve 0): eso no lo ve ningun compilador.
// Los bindings, los que escribe el renderizador: la iluminacion 31 (array) y
// 18 (compatible: el hueco de la sonda de la camara); el vidrio y el agua
// SkinnedPass::kGlassPlacedProbeBinding y kGlassSinglePlacedProbeBinding.
void placedProbeSamplers() {
    std::printf("Sampler de las sondas colocadas en cada shader y variante\n");
    const std::filesystem::path dir = CRAMION_SHADER_DIR;
    struct Expected {
        const char* file;
        int set;
        int array_binding;
        int single_binding;
    };
    constexpr int kGlassArray = static_cast<int>(gfx::SkinnedPass::kGlassPlacedProbeBinding);
    constexpr int kGlassSingle = static_cast<int>(gfx::SkinnedPass::kGlassSinglePlacedProbeBinding);
    const Expected expected[] = {{"lighting_body.glsl", 0, 31, 18},
                                 {"glass.frag", 2, kGlassArray, kGlassSingle},
                                 {"water.frag", 2, kGlassArray, kGlassSingle}};
    for (const Expected& e : expected) {
        const std::string text = stripComments(readText(dir / e.file));
        for (const bool compat : {false, true}) {
            const std::string active = activeLines(text, compat);
            const std::string macro = compat ? "#define PLACED_PROBE_SINGLE " : "#define PLACED_PROBE_ARRAY ";
            const std::string other = compat ? "#define PLACED_PROBE_ARRAY " : "#define PLACED_PROBE_SINGLE ";
            const std::size_t at = active.find(macro);
            const std::string sampler =
                at == std::string::npos ? std::string{}
                                        : trim(active.substr(at + macro.size(), active.find('\n', at) - at - macro.size()));
            // layout(set = S, binding = B) uniform samplerCube[Array] <sampler>;
            const std::string declaration =
                std::string(compat ? "uniform samplerCube " : "uniform samplerCubeArray ") + sampler + ";";
            const std::size_t line_end = sampler.empty() ? std::string::npos : active.find(declaration);
            const std::size_t line_begin =
                line_end == std::string::npos ? std::string::npos : active.rfind('\n', line_end) + 1;
            const std::string line =
                line_begin == std::string::npos ? std::string{} : active.substr(line_begin, line_end - line_begin);
            const auto number = [&](const char* key) {
                std::size_t k = line.rfind("layout(", 0) == 0 ? line.find(key) : std::string::npos;
                if (k != std::string::npos) k = line.find('=', k);
                return k == std::string::npos ? -1 : static_cast<int>(std::strtol(line.c_str() + k + 1, nullptr, 10));
            };
            const int set = number("set");
            const int binding = number("binding");
            const int wanted = compat ? e.single_binding : e.array_binding;
            const std::string what = std::string(e.file) + (compat ? " (compatible)" : " (Vulkan 1.3)") + ": " +
                                     trim(macro.substr(8)) + " = " + (sampler.empty() ? "?" : sampler) +
                                     " en set " + std::to_string(e.set) + ", binding " + std::to_string(wanted);
            check(!sampler.empty() && set == e.set && binding == wanted && active.find(other) == std::string::npos,
                  what.c_str());
        }
    }
}

// Lo que queda tras hornear (mergeBakedReflectionCubes): hornear todas y
// guardar quita los cubos de las sondas que no estan en el mundo; hornear una,
// o en memoria (scripts), los conserva (con World Partition pueden estar en
// una celda descargada), detras de los demas y mientras quepan.
void mergeCubes() {
    std::printf("Cubos tras hornear: podar o conservar los de las sondas que no estan\n");
    const auto ids = [](const std::vector<gfx::BakedReflectionCube>& cubes) {
        std::vector<std::uint64_t> out;
        for (const gfx::BakedReflectionCube& c : cubes) out.push_back(c.id.high);
        return out;
    };
    const auto id = [](std::uint64_t n) { return gfx::PlacedProbeId{n, n * 7 + 1}; };  // como cube()
    const std::vector<gfx::BakedReflectionCube> previous = {cube(1, 8, 2, 10), cube(2, 8, 2, 20), cube(3, 8, 2, 30)};
    const std::vector<gfx::PlacedProbeId> present = {id(1), id(3), id(4)};  // la 2 no esta en el mundo

    // Hornear todas y guardar (editor): la 2 se va, la 3 se sustituye en su
    // sitio y la 4 (nueva) va detras.
    const std::vector<gfx::BakedReflectionCube> baked = {cube(3, 8, 2, 99), cube(4, 8, 2, 40)};
    std::vector<gfx::BakedReflectionCube> merged = lighting::mergeBakedReflectionCubes(previous, present, baked, true);
    check(ids(merged) == std::vector<std::uint64_t>{1, 3, 4} && merged[1].texels == baked[0].texels,
          "podando: sin la que no esta; la horneada sustituye a la suya y la nueva va detras");

    // Sin podar (hornear una, o en memoria): la 2 se conserva, al final.
    merged = lighting::mergeBakedReflectionCubes(previous, present, {cube(3, 8, 2, 99)}, false);
    check(ids(merged) == std::vector<std::uint64_t>{1, 3, 2} && merged[2].texels == previous[1].texels,
          "sin podar: la que no esta en el mundo conserva su cubo, detras");
    check(ids(lighting::mergeBakedReflectionCubes(previous, present, {}, false)) == std::vector<std::uint64_t>{1, 3, 2},
          "sin hornear nada ni podar: los mismos cubos");

    // Lleno (kMaxPlacedProbeCubes): las que estan, enteras; la que no, fuera
    // (aunque este delante en la lista).
    std::vector<gfx::BakedReflectionCube> full = {cube(7, 4, 1, 1)};  // no esta en el mundo
    std::vector<gfx::PlacedProbeId> all_present;
    for (std::uint64_t i = 0; i < gfx::kMaxPlacedProbeCubes; ++i) {
        full.push_back(cube(100 + i, 4, 1, 1));
        all_present.push_back(id(100 + i));
    }
    merged = lighting::mergeBakedReflectionCubes(full, all_present, {}, false);
    const std::vector<std::uint64_t> full_ids = ids(merged);
    check(merged.size() == gfx::kMaxPlacedProbeCubes &&
              std::find(full_ids.begin(), full_ids.end(), std::uint64_t{7}) == full_ids.end(),
          "lleno: la que no esta en el mundo deja su sitio a las que estan");

    // Un id horneado que estaba entre los que no estan no sale dos veces.
    merged = lighting::mergeBakedReflectionCubes(previous, {id(1)}, {cube(2, 8, 2, 77)}, false);
    check(ids(merged) == std::vector<std::uint64_t>{1, 2, 3} && merged[1].texels == cube(2, 8, 2, 77).texels,
          "sin duplicados: el horneado nuevo manda");
}

// Un host de Graphics de prueba (sin GPU): cuenta los horneados y dice donde
// se horneo una sonda.
class ProbeHost final : public scripting::GraphicsHost {
public:
    int bakes = 0;
    std::vector<Uuid> only;
    Uuid baked_id;
    Vec3 baked_at{};
    std::vector<scripting::GraphicsOption> options() const override { return {}; }
    bool set(const std::string&, const scripting::GraphicsValue&, std::string& error) override {
        error = "no existe";
        return false;
    }
    std::vector<std::string> qualityLevels() const override { return {}; }
    bool setQuality(const std::string&, std::string&) override { return false; }
    std::string quality() const override { return "Personalizada"; }
    std::vector<std::pair<int, int>> resolutions() const override { return {}; }
    bool save(std::string&) override { return true; }
    int bakeReflectionProbes(ecs::World&, const std::vector<Uuid>& probes, std::string&) override {
        ++bakes;
        only = probes;
        return probes.empty() ? 2 : static_cast<int>(probes.size());
    }
    bool reflectionProbeBakedAt(const Uuid& id, Vec3& position) const override {
        if (id != baked_id) return false;
        position = baked_at;
        return true;
    }
};

// Graphics.reflectionProbes y Graphics.bakeReflectionProbes (GraphicsApi.cpp).
void scriptApi() {
    std::printf("API de scripts: Graphics.reflectionProbes y Graphics.bakeReflectionProbes\n");
    using scripting::api::Value;
    lighting::registerLightingComponents();
    ecs::World world;
    ecs::Entity room = world.create("Habitacion");
    room.setWorldPosition(Vec3{1.0f, 2.0f, 3.0f});
    room.add<lighting::ReflectionProbeBox>().priority = 2;
    ecs::Entity hall = world.create("Pasillo");
    hall.add<lighting::ReflectionProbeBox>();
    ecs::Entity lamp = world.create("Lampara");  // sin sonda

    scripting::ScriptSystem scripts;
    scripts.start(world);
    scripting::api::NativeApi& api = scripts.nativeApi();
    const auto entry = [](const Value& list, const ecs::Entity& e) -> const Value& {
        for (const Value& p : list.items()) {
            if (p["entity"].asEntity() == e.handle()) return p;
        }
        return Value::nil();
    };

    // Sin host (un programa sin renderizador): el estado, sin hornear; hornear, -1.
    Value list = api.call("Graphics.reflectionProbes");
    check(list.isArray() && list.size() == 2, "sin host: las dos sondas de la escena");
    check(entry(list, room).isObject() && !entry(list, room)["baked"].truthy() &&
              entry(list, room)["priority"].asNumber() == 2.0 && entry(list, room)["active"].truthy(),
          "sin host: sin hornear, con su prioridad");
    check(api.call("Graphics.bakeReflectionProbes").asNumber() == -1.0, "sin host: hornear da -1");

    ProbeHost host;
    host.baked_id = room.uuid();
    host.baked_at = Vec3{1.0f, 2.0f, 3.5f};  // se horneo a 0,5 m de donde esta
    scripts.setGraphics(&host);
    list = api.call("Graphics.reflectionProbes");
    const Value& r = entry(list, room);
    check(r["baked"].truthy() && r["stale"].truthy() && near(static_cast<float>(r["moved"].asNumber()), 0.5f, 1e-3f),
          "horneada en otro sitio: stale y cuanto se movio");
    const Value& h = entry(list, hall);
    check(h.isObject() && !h["baked"].truthy() && !h["stale"].truthy() && h["moved"].asNumber() == 0.0,
          "la otra, sin hornear");
    check(api.call("Graphics.bakeReflectionProbes").asNumber() == 2.0 && host.bakes == 1 && host.only.empty(),
          "sin entidad: todas");
    check(api.call("Graphics.bakeReflectionProbes", {Value::entity(room.handle())}).asNumber() == 1.0 &&
              host.bakes == 2 && host.only.size() == 1 && host.only[0] == room.uuid(),
          "con una entidad: solo esa");
    check(api.call("Graphics.bakeReflectionProbes", {Value::entity(lamp.handle())}).asNumber() == -1.0 &&
              host.bakes == 2,
          "una entidad sin Reflection Probe: -1 y no hornea");
    check(api.call("Graphics.bakeReflectionProbes", {Value("Habitacion")}).asNumber() == -1.0 && host.bakes == 2,
          "un nombre en vez de la entidad: -1 (no hornea todas)");
    scripts.setGraphics(nullptr);
    scripts.stop();
}

}  // namespace

int main() {
    sizes();
    weights();
    projection();
    selection();
    blending();
    packing();
    file();
    component();
    single();
    compressedFile();
    shaderLightLayout();
    placedProbeSamplers();
    mergeCubes();
    scriptApi();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
