// Niveles de detalle de los modelos rigidos (coches, edificios, terreno, rocas).
// Interno de MeshLod.cpp.
//
// Lo que se hacia antes (meshoptimizer material a material, con la normal y la
// UV sumadas al error) no servia con modelos de verdad: no cruzaba las costuras
// ni los bordes entre materiales, y el error que daba no era una distancia. Un
// coche de 892.000 triangulos tenia un nivel de 433.000 que se separaba 1,6 cm de
// la malla pero decia 22, y el motor no lo usaba nunca: a 50 m iba entero a la
// vista y a cada cascada de sombra.
//
// Aqui se juntan vertices (a -> su vecino b) en todo el modelo a la vez y cada
// paso se mide de verdad: los puntos de la malla original que caian en lo que
// cambia se comparan con lo que queda. Cuentan:
//   - la distancia;
//   - la textura: cuanto resbala, en unidades del modelo (no de UV);
//   - el material: un cristal pintado en una pared plana no desaparece porque la
//     pared siga en su sitio;
//   - el sombreado (normal y color de vertice), por lo que ocupa.
// Lo que no cabe en una costura no frena: el triangulo que cruza se queda con su
// textura en un vertice nuevo. Nada suma mas que su propio tamano: una pieza de
// 2 cm no puede costar mas de 2 cm.
//
// Lo que esta hecho de muchas piezas sueltas (las hojas de un arbol, las tejas) no
// se puede juntar ni quitar: a cierta distancia se irian todas a la vez y quedaria
// el tronco pelado. Cuando cada pieza ya ocupa un pixel o dos se deja una parte,
// repartida, y se agranda para que entre todas tapen lo mismo.
#pragma once

#include "CramionFX/asset/Model.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cramion::asset {

class RigidLod {
public:
    // Un vertice que no estaba en el modelo: la esquina de un triangulo que se
    // movio y conserva su textura. Lo que no esta aqui, como en `source`.
    struct Added {
        std::uint32_t source = 0;
        core::Vec3 position{0.0f, 0.0f, 0.0f};
        core::Vec3 normal{0.0f, 1.0f, 0.0f};
        core::Vec2 uv{0.0f, 0.0f};
        core::Vec2 lightmap_uv{0.0f, 0.0f};
        std::uint32_t color = 0xFFFFFFFFu;
    };
    // Los triangulos de un material. Indices: los del modelo y, desde
    // vertexCount(), los de added().
    struct Part {
        std::uint32_t material = 0;
        std::vector<std::uint32_t> indices;
    };
    struct Level {
        std::vector<Part> parts;
        std::size_t triangles = 0;
        // Lo que mas se separa de la malla, en unidades del modelo.
        float error = 0.0f;
    };

    enum class Use : std::uint8_t {
        Skip,    // no entra
        Solid,
        Cutout,  // recorta por alfa: cada hoja es una carta suelta
    };
    // `use[material]`. false = no hay ningun nivel que valga, o `cancel` lo paro.
    bool build(const ModelData& model, const std::vector<Use>& use, std::size_t max_levels,
               const std::atomic<bool>* cancel = nullptr);

    std::size_t vertexCount() const { return vertex_count_; }
    const std::vector<Level>& levels() const { return levels_; }
    const std::vector<Added>& added() const { return added_; }

    // El vertice `added()[i]` entero.
    static SkinnedVertex vertex(const ModelData& model, const Added& added);

private:
    std::size_t vertex_count_ = 0;
    std::vector<Level> levels_;
    std::vector<Added> added_;
};

}  // namespace cramion::asset
