#ifndef CRAMION_ASSET_PLANT_BRUSH_H
#define CRAMION_ASSET_PLANT_BRUSH_H

// Arbustos, zarzas y matas grandes (PlantBrush.cpp) y lo caido en el suelo
// (PlantLitter.cpp). Interno de CramionFX.

#include "PlantBuilder.h"

namespace cramion::asset::plants {

// Las mallas de los tipos nuevos (false: `kind` no es de los suyos).
bool buildBrush(Builder& b, Rng& rng, PlantKind kind, int variant);
bool buildLitter(Builder& b, Rng& rng, PlantKind kind, int variant);

// Lo que se proyecta en la capa `layer` de buildPlantCluster: una ramita de pie
// (eje Y, desde el origen) mirando hacia +Z.
void canonicalCluster(Builder& b, int layer);
void canonicalLitter(Builder& b, int layer);

// Cuanto mide ese dibujo (m).
struct ClusterExtent {
    float width = 0.1f;
    float height = 0.1f;
    float below = 0.0f;   // lo que baja del pie de la ramita
    float length = 0.1f;  // el tallo de la ramita
};
ClusterExtent clusterExtent(int layer);
// Y el color (sRGB) de las piezas que lo llevan: el medio de las hojas de esa especie.
Vec3 clusterColor(int layer);

}  // namespace cramion::asset::plants

#endif  // CRAMION_ASSET_PLANT_BRUSH_H
