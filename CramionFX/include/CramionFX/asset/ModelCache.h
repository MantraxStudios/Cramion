#ifndef CRAMION_ASSET_MODEL_CACHE_H
#define CRAMION_ASSET_MODEL_CACHE_H

#include "CramionFX/asset/Model.h"

#include <filesystem>
#include <iosfwd>

namespace cramion::asset {

// Cache binaria de un modelo ya convertido al formato del motor.
//
// Importar un escenario grande con assimp (San Miguel: un OBJ de 1.1 GB,
// ~10 millones de triangulos) tarda minutos: hay que parsear texto, unir
// vertices repetidos y calcular tangentes. El resultado se guarda tal cual
// (vertices, indices, materiales, jerarquia y las texturas aun comprimidas)
// y los arranques siguientes lo leen en segundos.
//
// La cache se invalida sola si el archivo original cambia de tamano o de
// fecha, o si cambia kModelCacheVersion (formato de ModelData); la de un OBJ,
// tambien si cambia kObjReaderRevision (lo que saca su lector).

// Lee la cache si existe y corresponde a `source`. Devuelve false si no.
bool readModelCache(const std::filesystem::path& cache, const std::filesystem::path& source,
                    ModelData& out);

// Escribe la cache. Lanza std::runtime_error si no puede.
void writeModelCache(const std::filesystem::path& cache, const std::filesystem::path& source,
                     const ModelData& model);

// Solo el contenido del modelo (mallas, materiales, texturas, esqueleto y
// animaciones), sin la cabecera de la cache: lo usan los .crdata de
// CramionCore, que llevan su propia cabecera. Las texturas se guardan tal
// como esten en el modelo (encoded + source_path).
void writeModelPayload(std::ostream& stream, const ModelData& model);
// `skip_texture_bytes`: los pixeles y los bytes codificados de las texturas
// se saltan en el stream sin leerlos (quedan su nombre, tamano y formato):
// para quien solo quiere la geometria. `payload_end`: donde acaba este
// contenido en el stream (los bloques opcionales del final, como el color de
// vertice, se leen hasta ahi); -1 = hasta el final del stream. Con contenido
// de una version anterior (sin bloques) hay que darlo: si no, se leeria lo
// que venga detras.
bool readModelPayload(std::istream& stream, ModelData& out, bool skip_texture_bytes = false,
                      std::streampos payload_end = -1);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_MODEL_CACHE_H
