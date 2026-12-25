#ifndef CRAMION_ASSET_TREE_ATLAS_H
#define CRAMION_ASSET_TREE_ATLAS_H

// Las cortezas y las hojas de los arboles realistas (TreeLook::Realistic): fotos
// CC0 de ambientCG y Poly Haven montadas en ramitas, a 1024 y ya en BC7 con sus
// mips. Van en un solo archivo, `arboles.crtex`, junto a los shaders (viaja con
// el motor y con cada juego exportado); de el se leen solo las especies en uso.
//
//   cabecera  "CRARBOL1", lado, mips, capas (uint32)
//   por capa  nombre (16 bytes: "c_" corteza u "h_" hojas y la especie) y, del
//             color y de los datos: donde empieza, bytes zlib y bytes sin comprimir
//   datos     color (sRGB, alfa de recorte) y normal xy + oclusion + rugosidad
//             (corteza) o translucidez (hoja), todos los mips seguidos

#include "CramionFX/asset/TreeGenerator.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace cramion::asset {

struct TreeAtlasLayers {
    std::uint32_t size = 0;
    std::uint32_t mips = 0;
    // [capa][nivel], en bloques BC7. Dos capas por especie: su corteza y sus hojas
    // (kTreeLayerRealBark y kTreeLayerRealLeaf + especie * kTreeLayersPerSpecies).
    std::vector<std::vector<std::vector<std::uint8_t>>> albedo;
    std::vector<std::vector<std::vector<std::uint8_t>>> normal;
};

inline constexpr const char* kTreeAtlasFile = "arboles.crtex";

// Una superficie mas (ver kTreeSurface* en TreeGenerator.h): la madera del arbol seco.
// No tiene hojas: su segunda capa es la corteza que le queda, a placas (foliage.frag).
inline constexpr std::uint32_t kTreeSurfaceDeadWood = 7;

// Las dos capas de cada especie de `kinds`, en su orden. false (y `error`) si falta el
// archivo, esta cortado o no trae alguna.
bool readTreeAtlas(const std::filesystem::path& file, std::span<const TreeKind> kinds, TreeAtlasLayers& out,
                   std::string* error = nullptr);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_TREE_ATLAS_H
