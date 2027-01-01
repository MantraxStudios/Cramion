#ifndef CRAMION_ASSET_LOD_CACHE_H
#define CRAMION_ASSET_LOD_CACHE_H

// Los niveles de detalle automaticos (asset::generateLods), ya hechos y en disco.
// Hacerlos cuesta mucho mas que leer el modelo (cada paso se mide contra la malla
// original) y para la misma malla salen siempre iguales, asi que se hacen una vez:
//
//   - En el editor, en la cache del proyecto (Library/Cache/Lods).
//   - Al exportar van en el paquete (LodCache/): quien juega no calcula nada. Ahi el
//     nombre sale solo de la malla; lo que recorta por alfa ya lo miro el editor,
//     que tiene las texturas enteras.
//   - Lo que no este ahi (un mod, una malla hecha al jugar), en la cache del usuario.
//
// Sin carpetas (pruebas y herramientas) no se lee ni se guarda nada. Para comparar,
// CRAMION_LOD_CACHE=0 (sin cache) o CRAMION_LOD_CACHE=<carpeta> (otra, y sin los del
// paquete).

#include "CramionFX/asset/Model.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace cramion::asset {

// Donde se buscan y se guardan los que se hacen. Vacia = no se guardan.
void setLodCacheFolder(const std::filesystem::path& folder);
// Los que trae el juego exportado (solo lectura; puede estar dentro del .crpack).
// Vacia = ninguno.
void setShippedLodFolder(const std::filesystem::path& folder);

// false: generateLods no hace nada (un servidor dedicado no dibuja).
void setAutomaticLods(bool on);

// Exportar: deja los niveles de un modelo ya cargado en `folder`, con el nombre que
// buscara el juego. `key` = 0: no hay nada que llevar (sus niveles los puso quien hizo
// el modelo, o son pocos triangulos y se hacen en un momento). Dos modelos con la
// misma malla y distinto `content` (uno recorta por alfa y el otro no) no pueden ir
// los dos: entonces, ninguno.
struct ShippedLods {
    std::uint64_t key = 0;
    std::uint64_t content = 0;
    std::filesystem::path file;
};
ShippedLods shipLods(const ModelData& model, const std::filesystem::path& folder);

// Un proyecto grande abierto por primera vez son minutos de CPU. Con `on`, generateLods
// hace al momento los que caben en `seconds` (de CPU, desde que se puso la carpeta) y
// los demas quedan para unos hilos de poca prioridad: ese modelo va mientras tanto con
// los rapidos de la 4.1 (ModelData::provisional_lods) y los buenos salen de la cache la
// proxima vez que se lea. Apagado (como empieza): todos al momento. Necesita carpeta.
void setLodsInBackground(bool on, float seconds = 10.0f);
// Los que pida este hilo mientras viva, al momento (exportar).
class BuildLodsNow {
public:
    BuildLodsNow();
    ~BuildLodsNow();
    BuildLodsNow(const BuildLodsNow&) = delete;
    BuildLodsNow& operator=(const BuildLodsNow&) = delete;

private:
    bool before_;
};
// Cuantos quedan por hacer en segundo plano.
std::size_t lodsWaiting();

// Cuantos modelos han salido de cada sitio desde que empezo el programa, los que se
// dejaron para el segundo plano y los segundos (de CPU, sumando hilos) que costaron los
// que hubo que hacer.
struct LodCacheStats {
    std::uint32_t shipped = 0;
    std::uint32_t cached = 0;
    std::uint32_t built = 0;
    std::uint32_t later = 0;
    float seconds = 0.0f;
};
LodCacheStats lodCacheStats();

// La version de lo guardado (kLodVersion): cambia al cambiar lo que sale de generateLods.
std::uint32_t lodCacheVersion();

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_LOD_CACHE_H
