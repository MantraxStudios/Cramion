#ifndef CRAMION_CORE_NAVIGATION_NAVMESH_FILE_H
#define CRAMION_CORE_NAVIGATION_NAVMESH_FILE_H

// <escena>.crnav: la malla de navegacion horneada de una escena (3.0). Solo
// el contenedor (bytes): que se guarda y cuando vale lo decide el
// NavigationSystem (NavigationSystem.cpp). El codigo va en CramionAssets
// (src/asset/NavMeshFile.cpp) porque necesita zstd.
//
// Binario, little endian y versionado:
//
//   cabecera (64 bytes)
//     char magic[4] "CRNV"   u32 version (1)   u32 flags (0)   u32 0
//     u64 hash de las entradas (la suma de los de todas las baldosas)
//     u64 indice sin comprimir   u64 indice guardado (zstd)   u64 FNV-1a del indice guardado
//     u64 bytes de los datos (detras del indice)   u64 0
//   indice (zstd)
//     u32 + texto: datos del horneado (JSON)
//     u32 tipos de agente; por tipo: u16 + nombre, u64 clave, u64 hash de sus
//         ajustes, f32 radio, altura, escalon y pendiente
//     u32 baldosas; por baldosa: u32 tipo, i32 x, i32 z, u64 hash de sus
//         entradas, u32 flags (bit 0: zstd), u32 bytes de Detour (0 = baldosa
//         sin malla), u32 bytes guardados, u64 posicion en los datos, u64
//         FNV-1a de lo guardado
//   datos: las baldosas una detras de otra, cada una comprimida aparte (al
//          cargar solo se descomprime la que se usa; en memoria se quedan
//          comprimidas)
//
// Una version mas nueva que la que se sabe leer se rechaza (y la malla se
// genera como siempre); las viejas se seguiran leyendo.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cramion::navigation {

inline constexpr std::uint32_t kNavMeshFileVersion = 1;

struct NavBakeLayer {
    std::string name;            // nombre del tipo de agente
    std::uint64_t key = 0;       // clave del tipo (hash del nombre)
    std::uint64_t geometry = 0;  // hash de sus ajustes (informativo)
    float radius = 0.0f;
    float height = 0.0f;
    float max_step_height = 0.0f;
    float max_slope = 0.0f;
};

struct NavBakeTile {
    std::uint32_t layer = 0;  // indice en NavBakeData::layers
    std::int32_t x = 0;
    std::int32_t z = 0;
    std::uint64_t hash = 0;          // hash de sus entradas
    std::uint32_t raw_size = 0;      // bytes de los datos de Detour (0 = baldosa sin malla)
    // Para escribir: los datos de Detour tal cual (si esta vacio y raw_size >
    // 0 se escribe `packed`, p. ej. lo de un archivo anterior).
    std::vector<std::uint8_t> data;
    // Como van en el archivo (lo que deja readNavMeshFile; navTileData los saca).
    std::vector<std::uint8_t> packed;
    bool packed_zstd = false;
    std::uint64_t packed_hash = 0;  // FNV-1a de `packed`
};

struct NavBakeData {
    std::uint64_t inputs_hash = 0;
    std::string info;
    std::vector<NavBakeLayer> layers;
    std::vector<NavBakeTile> tiles;
};

// Escribe a un temporal y lo renombra (un corte a medias no deja un .crnav roto).
bool writeNavMeshFile(const std::filesystem::path& file, const NavBakeData& data, std::string* error = nullptr,
                      std::size_t* bytes_written = nullptr);
// false (y `error`) si no existe, esta roto o es de una version mas nueva.
// Las baldosas quedan comprimidas (packed): navTileData las saca.
bool readNavMeshFile(const std::filesystem::path& file, NavBakeData& data, std::string* error = nullptr);
// Los datos de Detour de una baldosa (de `data` o descomprimiendo `packed`,
// comprobando su huella). false si estan rotos.
bool navTileData(const NavBakeTile& tile, std::vector<std::uint8_t>& out);

}  // namespace cramion::navigation

#endif  // CRAMION_CORE_NAVIGATION_NAVMESH_FILE_H
