// Niveles de detalle de los modelos "de bloques" (voxeles: MagicaVoxel, Minecraft
// y parecidos). Interno de MeshLod.cpp.
//
// Un simplificador de mallas no puede con ellos: cada cara lleva sus cuatro
// vertices, las normales son seis y donde dos cubos se tocan por una arista la
// malla no es una variedad, asi que no hay arista que colapsar. Una palmera de
// 10.900 triangulos se quedaba sin un solo nivel que sirviera, a cualquier
// distancia. Aqui se hace al reves: se recupera el volumen (todas las caras caen
// en una rejilla) y se rehace con cubos 2, 3, 5... veces mas grandes.
#pragma once

#include "CramionFX/asset/Model.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cramion::asset {

class BlockLod {
public:
    // Las caras de un nivel de un mismo material. Indices en Level::vertices.
    struct Part {
        std::uint32_t material = 0;
        std::vector<std::uint32_t> indices;
    };
    struct Level {
        std::vector<SkinnedVertex> vertices;
        std::vector<std::uint32_t> colors;  // solo si el modelo trae color de vertice
        std::vector<Part> parts;
        std::size_t triangles = 0;
        // Cuanto se desvia de la malla, en unidades del modelo: medio cubo.
        float error = 0.0f;
    };

    // `usable[material]`: los que pueden entrar (opacos y sin recorte por alfa).
    // false = no es de bloques: alguna cara no cae en la rejilla, o no compensa.
    bool build(const ModelData& model, const std::vector<bool>& usable);

    // Los triangulos de LOD0 que sustituye (los de los materiales de `usable`).
    std::size_t triangles() const { return source_triangles_; }

    // El modelo con cubos de `k` bloques de lado.
    Level level(int k) const;

private:
    // Un trozo plano con la misma proyeccion de la textura (un rectangulo casi
    // siempre): de el salen el material y la UV de las caras grandes.
    struct Chart {
        std::uint32_t vertex[3] = {0, 0, 0};  // el triangulo de referencia
        std::uint32_t material = 0;
        std::uint8_t side = 0;  // 0..5: -X +X -Y +Y -Z +Z
        bool flip = false;      // el orden de los vertices respecto a la normal
        int plane = 0;
        int low[2] = {0, 0};   // su caja en la rejilla, en los otros dos ejes
        int high[2] = {0, 0};
    };
    // Una cara de un bloque: la celda solida que la tiene y de que trozo es.
    struct Face {
        std::int16_t cell[3] = {0, 0, 0};
        std::uint8_t side = 0;
        std::uint32_t chart = 0;
    };
    struct Cell {
        std::int16_t at[3] = {0, 0, 0};
    };

    std::size_t index(int x, int y, int z) const {
        return (static_cast<std::size_t>(z) * static_cast<std::size_t>(size_[1]) + static_cast<std::size_t>(y)) *
                   static_cast<std::size_t>(size_[0]) +
               static_cast<std::size_t>(x);
    }

    const ModelData* model_ = nullptr;
    float step_ = 0.0f;
    float origin_[3] = {0.0f, 0.0f, 0.0f};
    int size_[3] = {0, 0, 0};
    std::size_t source_triangles_ = 0;
    std::vector<Chart> charts_;
    std::vector<Face> faces_;
    std::vector<Cell> solid_;
    std::size_t silhouette_ = 0;  // celdas que tapa en los tres ejes
};

}  // namespace cramion::asset
