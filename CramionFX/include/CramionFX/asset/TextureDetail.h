#ifndef CRAMION_ASSET_TEXTURE_DETAIL_H
#define CRAMION_ASSET_TEXTURE_DETAIL_H

// Que mips de sus texturas necesita un modelo tal como se ve (el streaming de
// texturas, VulkanRenderer::streamModels). La GPU elige el mip por cuantos
// texeles caen en un pixel: para que quitar los mips grandes no se note hay
// que contar lo mismo, texeles contra pixeles:
//
//  - Texeles: los que tiene la textura a lo ancho del radio del modelo. Salen
//    de sus triangulos (cuanta UV cubre cada metro), del tiling de su material
//    y del tamano de la imagen.
//  - Pixeles: los que mide ese mismo radio en la pantalla, a la distancia del
//    punto MAS CERCANO del modelo y a la resolucion de salida (la interna de
//    DLSS o FSR no: el sesgo de mips ya pide los de la salida).
//
// Antes solo se miraba lo grande que se veia el modelo entero (mas de 400
// pixeles de radio: la textura entera; mas de 150, la mitad...), a su centro y
// a la resolucion interna: un personaje a 4 m con DLSS Rendimiento se quedaba
// con un cuarto de su textura, y una taza junto a la camara, tambien.
//
// Sin Vulkan: se prueba solo (CramionTextureTests).

#include <CramionFX/asset/Model.h>
#include <CramionFX/core/Math.h>

#include <cstdint>
#include <vector>

namespace cramion::asset {

// Niveles que puede perder una textura (y nunca baja de kMinTextureLodSide).
inline constexpr int kMaxTextureLod = 5;
inline constexpr std::uint32_t kMinTextureLodSide = 64;

struct TextureSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// Las texturas de un modelo, para elegir sus mips.
struct TextureDetail {
    // Texeles de su textura mas densa a lo ancho del radio del modelo (0 = no se
    // sabe, o es una paleta: siempre entera).
    float texels = 0.0f;
    // De cada textura, los niveles que tarda mas que esa en perder el primero:
    // una de 512 al lado de otra de 4K en la misma malla pierde 3 menos.
    std::vector<std::uint8_t> keep;
    // La caja y el radio de la malla, en las unidades de sus vertices.
    core::Vec3 box_min{};
    core::Vec3 box_max{};
    float radius = 0.0f;

    // Niveles que pierde la textura `t` cuando el modelo pide `lod`.
    int level(std::size_t t, int lod) const {
        return t < keep.size() ? (lod > keep[t] ? lod - keep[t] : 0) : lod;
    }
};

// `sizes`: el tamano entero de cada textura (0 = no se sabe: como si fuera de 2K).
TextureDetail textureDetail(const ModelData& model, const std::vector<TextureSize>& sizes);

// Tamano de una textura sin decodificarla: el suyo o, si es perezosa, el que se
// apunto al subirla (rememberTextureSize) o el de la cabecera de su cache. 0 = no se sabe.
TextureSize textureSize(const TextureData& texture);
void rememberTextureSize(const TextureData& texture, TextureSize size);

// Los niveles que sobran si el radio del modelo mide `pixels` pixeles de salida.
int textureLodFor(float texels, float pixels);

// Distancia de `eye` a la caja de una malla puesta en el mundo con `transform` (0 = dentro).
float boxSurfaceDistance(const core::Mat4& transform, const core::Vec3& box_min, const core::Vec3& box_max,
                         const core::Vec3& eye);

// Con la VRAM justa todos piden menos detalle, pero no por igual: la parte que
// le toca a un modelo que cubre `coverage` de media pantalla (1 = la llena). Lo
// pequeno lo cede entero; lo que se tiene delante, un tercio.
float textureLodShare(float coverage);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_TEXTURE_DETAIL_H
