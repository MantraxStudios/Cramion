// Lo que MeshLod.cpp y LodCache.cpp necesitan uno del otro. Interno de asset/.
#pragma once

#include "CramionFX/asset/Model.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace cramion::asset {

// --- De MeshLod.cpp ---

// Merece la pena guardar los niveles de este modelo (los de pocos triangulos se hacen
// en menos de lo que se tarda en abrir un archivo).
bool lodsWorthStoring(const ModelData& model);
// Como se hacen los niveles (las variables de entorno para comparar).
std::uint64_t lodModes();
// Hace los niveles de un modelo que no tiene ninguno y los guarda con esa clave. Para el
// segundo plano: en serie, y `cancel` lo deja a medias (sin guardar nada).
void buildAndStoreLods(ModelData& model, const std::vector<std::uint8_t>& cutouts, std::uint64_t geometry, std::uint64_t key,
                       const std::atomic<bool>& cancel);

// --- De LodCache.cpp ---

// Hay alguna carpeta donde mirar.
bool lodCacheActive();
// Todo lo que decide los niveles salvo que materiales recortan por alfa. Nunca 0.
std::uint64_t lodGeometryKey(const ModelData& model, std::uint64_t modes);
// La misma con eso: `cutout[material]`.
std::uint64_t lodKey(std::uint64_t geometry, const std::vector<std::uint8_t>& cutout);

// Ponen los niveles en `model` (sin niveles hasta ahora). false = no estan.
bool readShippedLods(ModelData& model, std::uint64_t geometry);
bool readCachedLods(ModelData& model, std::uint64_t geometry, std::uint64_t key);
// `seconds`: lo que costo hacerlos.
void storeLods(const ModelData& model, std::uint64_t geometry, std::uint64_t key, float seconds);

// --- De LodLater.cpp ---

// Estos niveles (`seconds`: lo que costaran) ya no caben en los que se hacen al momento
// (setLodsInBackground). Si caben, cuentan como gastados.
bool lodsCanWait(float seconds);
// A la cola del segundo plano: el modelo sin niveles (se guarda su malla, compartida).
void buildLodsLater(const ModelData& model, std::vector<std::uint8_t> cutouts, std::uint64_t geometry, std::uint64_t key);
std::uint32_t lodsLeftForLater();
// Otra carpeta (o ninguna): lo que quede en la cola se tira y el cupo empieza de nuevo.
void restartLodQueue();

}  // namespace cramion::asset
