#ifndef CRAMION_ASSET_GROUND_TEXTURE_H
#define CRAMION_ASSET_GROUND_TEXTURE_H

// Las fotos de un suelo listas para terrain_layers.glsl (el terreno sin
// repeticion): cada capa es una o dos laminas y cada lamina, dos imagenes:
//
//   - color: rgb = la foto, a = su altura (del mapa de altura, del de
//     superficie, del alfa de la foto o, si no trae ninguna, de su claridad);
//   - detalle: rg = normal, b = rugosidad, a = oclusion.
//
// Tambien lo que el shader necesita saber de la foto para ponerla sin
// repeticion: su media (la mezcla de trozos conserva el contraste alrededor de
// ella), cuanto contraste pierde de lejos y si tiene una direccion (rastros de
// arena, vetas: girarla la delataria).
//
// Comprimir una lamina a BC7 cuesta algo menos de un segundo de CPU: se hace una
// vez y se guarda en la cache del usuario con una clave que sale del contenido
// de sus archivos (cambiar una foto solo rehace la suya). No depende de Vulkan.

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace cramion::asset {

struct GroundTextureInfo {
    // Media de rgb (sRGB, como la mezcla el terreno) y de la altura (el alfa).
    std::array<float, 4> mean{1.0f, 1.0f, 1.0f, 0.5f};
    // Por cuanto se multiplica el contraste cuando la foto entera ocupa unos 40
    // pixeles: lo que la media le quita.
    float far_gain = 1.0f;
    // Giro maximo de cada trozo (radianes): pi si no tiene direccion.
    float spin = 3.14159265f;
    float direction = 0.0f;  // 0 = igual en todas, 1 = rayas
};

// `rgba`: size x size pixeles (size, potencia de dos o multiplo de 32).
GroundTextureInfo analyzeGroundTexture(const std::vector<std::uint8_t>& rgba, std::uint32_t size);

// El alfa lleva algo (no es siempre el mismo valor): es una altura.
bool hasAlphaDetail(const std::vector<std::uint8_t>& rgba);

// Una altura para el alfa, de la claridad de la propia foto (lo claro sobresale;
// grietas y huecos, oscuros), sin sus manchas grandes y con media 0,5.
void heightFromLuminance(std::vector<std::uint8_t>& rgba, std::uint32_t size);

// Los archivos de una lamina (los que falten, vacios).
struct GroundSliceFiles {
    std::filesystem::path color;
    std::filesystem::path normal;
    std::filesystem::path surface;  // R = oclusion, G = rugosidad, B = altura
    std::filesystem::path height;   // en gris
    bool empty() const { return color.empty() && normal.empty() && surface.empty() && height.empty(); }
};

using GroundMips = std::vector<std::vector<std::uint8_t>>;  // de mayor a menor, RGBA8 o bloques BC7

struct GroundSlice {
    GroundTextureInfo info;
    bool has_color = false;
    bool has_normal = false;
    bool has_surface = false;  // b y a del detalle: rugosidad y oclusion
    bool compressed = false;   // BC7 (si no, RGBA8)
    std::uint32_t color_side = 0;
    std::uint32_t detail_side = 0;
    GroundMips color;
    GroundMips detail;
};

// El lado mayor de las fotos de la lamina (sin decodificarlas): 0 si no hay.
struct GroundSourceSide {
    std::uint32_t color = 0;
    std::uint32_t detail = 0;
};
GroundSourceSide groundSourceSide(const GroundSliceFiles& files);

// Lee la lamina: RGBA8 con todos sus mips. Lo que no se pueda leer queda como si
// no estuviera (blanco, plano) y se avisa por la consola.
GroundSlice loadGroundSlice(const GroundSliceFiles& files, std::uint32_t color_side, std::uint32_t detail_side);

// A BC7, en `threads` hilos. false si `stop`.
bool compressGroundSlice(GroundSlice& slice, unsigned threads, const std::atomic<bool>& stop);

// Clave de la lamina comprimida: el contenido de sus archivos y los tamanos. 0
// si alguno no se puede leer.
std::uint64_t groundSliceKey(const GroundSliceFiles& files, std::uint32_t color_side, std::uint32_t detail_side);
// Donde se guarda (vacio: sin cache de usuario).
std::filesystem::path groundCacheFile(std::uint64_t key);
bool readGroundCache(const std::filesystem::path& file, std::uint64_t key, GroundSlice& slice);
bool writeGroundCache(const std::filesystem::path& file, std::uint64_t key, const GroundSlice& slice);

// Bytes de todos los mips de un cuadrado de `side` (`compressed`: BC7).
std::size_t groundMipBytes(std::uint32_t side, bool compressed);
std::uint32_t groundMipCount(std::uint32_t side);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_GROUND_TEXTURE_H
