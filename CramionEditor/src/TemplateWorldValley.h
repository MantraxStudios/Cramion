#ifndef CRAMION_EDITOR_TEMPLATE_WORLD_VALLEY_H
#define CRAMION_EDITOR_TEMPLATE_WORLD_VALLEY_H

// El valle de la plantilla "mundo", tallado alrededor de su rio y no al reves:
// la forma sale de lo que hace el agua de verdad.
//
//   - El eje hace meandros. En cada curva la corriente come por fuera (talud
//     empinado y poza) y deja por dentro lo que arrastra (playa de cantos).
//   - Entre curva y curva no cubre: el rapido, donde se ve el fondo.
//   - Al lado, una vega casi llana, mas estrecha por la orilla que se come el
//     rio. Detras, las laderas, con espolones que tapan la curva siguiente.
//
// Todo en metros. El rio baja hacia +Z.

#include <CramionFX/core/Math.h>

#include <vector>

namespace cramion::editor::templates {

// Un punto del suelo, visto desde el rio.
struct ValleyPoint {
    float along = 0.0f;   // m de rio desde el principio
    float side = 0.0f;    // m al eje del rio (con signo: a un lado o al otro)
    float edge = 0.0f;    // m a la orilla (negativo = dentro del cauce)
    float outer = 0.5f;   // 1 = orilla de fuera de la curva, 0 = la de dentro
    float plain = 0.0f;   // m de vega en esta orilla
    float water = 0.0f;   // altura del agua (mundo)
    float ground = 0.0f;  // altura del suelo (mundo)
};

class Valley {
public:
    struct Node {
        core::Vec2 position{};  // x, z
        core::Vec2 tangent{};   // hacia abajo
        float along = 0.0f;
        float bend = 0.0f;      // -1..1: hacia que lado queda la orilla de fuera
        float half = 0.0f;      // m del eje a la orilla
    };

    // De -half_length a half_length en Z.
    explicit Valley(float half_length);

    ValleyPoint at(float x, float z) const;
    float waterAt(float z) const;  // la altura del agua
    const std::vector<Node>& nodes() const { return nodes_; }
    // El punto del eje a `along` metros del principio.
    Node nodeAt(float along) const;
    // Mundo de un punto a `along` metros y a `side` del eje.
    core::Vec2 place(float along, float side) const;

private:
    std::vector<Node> nodes_;
    float first_z_ = 0.0f;
};

// Ruido suave, de -1 a 1 (el mismo en cualquier maquina).
float valleyNoise(float x, float y);
float valleyFbm(float x, float y, int octaves);
// Crestas: 1 en el filo.
float valleyRidges(float x, float y, int octaves);

}  // namespace cramion::editor::templates

#endif  // CRAMION_EDITOR_TEMPLATE_WORLD_VALLEY_H
