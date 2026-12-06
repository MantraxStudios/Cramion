#ifndef CRAMION_CORE_ECS_PREFAB_NESTING_H
#define CRAMION_CORE_ECS_PREFAB_NESTING_H

// Interno de Prefab.cpp y PrefabNesting.cpp: resolver un .crprefab con
// anidados o variante en el documento plano de siempre y la operacion
// inversa al guardar (ver "Anidados y variantes" en Prefab.h).

#include "CramionCore/Uuid.h"
#include "CramionCore/ecs/Prefab.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace cramion::ecs {

// Un .crprefab ya parseado (ver parsePrefabText en Prefab.h). Tambien la
// "linea base" de la pestana de un prefab (parsePrefabBaseline): los registros
// tal como los dan su base y sus anidados.
struct ParsedPrefab {
    nlohmann::json root;
    int revision = 0;
};

}  // namespace cramion::ecs

namespace cramion::ecs::detail {

// Una instancia de otro prefab que estaba dentro de la que se aplica y pasa a
// ser un enlace (prefab.SaveNested). `id` es el de su raiz en este prefab.
struct NewNestedPart {
    std::string id;
    Uuid prefab;
    std::filesystem::path file;
};

// prefab.SaveNested (las instancias de otros prefabs que hay dentro se guardan
// como enlaces en vez de copias sueltas).
bool saveNestedEnabled();
// Apunta que se escribio un .crprefab (prefabWriteGeneration).
void notePrefabWrite();

// El .crprefab tiene variante (variantOf) o algun registro anidado (nestedPrefab).
bool hasPrefabStructure(const nlohmann::json& raw);
// Documento plano. false (y `error`) si falta la base o hay un ciclo.
bool resolvePrefabJson(const nlohmann::json& raw, const std::filesystem::path& file, nlohmann::json& out,
                       std::string* error);
// Lo inverso: `records` son los registros planos nuevos (ids del prefab).
// Escribe en `out` "entities" (con los registros anidados y sus
// diferencias) y, en una variante, "variantOf" y "patches". `self` es el
// UUID del prefab que se guarda (detecta ciclos).
bool unresolvePrefab(const nlohmann::json& previous_raw, const std::filesystem::path& file, const Uuid& self,
                     const nlohmann::json& records, const std::vector<NewNestedPart>& added, nlohmann::json& out,
                     std::string* error);
// El prefab `prefab` (en `file`) depende de `target` (o es el mismo).
bool prefabFileDependsOn(const std::filesystem::path& file, const Uuid& target);
// Id de la entidad `child` de un anidado cuya raiz es `nested` en el prefab que lo contiene.
std::string nestedEntityId(const std::string& nested, const std::string& child);
// Ruta de un prefab para un enlace: relativa a la carpeta de `from`, con "/".
std::string prefabLinkPath(const std::filesystem::path& target, const std::filesystem::path& from);
// La lista de `component` que el escritor omite cuando esta vacia
// (MeshRenderer.blend_shapes, ver MeshRenderer::reflect), o nullptr. En los
// registros, sin esa clave = lista vacia: comparar, sincronizar y revertir
// lo tienen que tratar asi (el lector deja como esta lo que no viene).
inline const char* omittedEmptyList(const std::string& component) {
    return component == "MeshRenderer" ? "blend_shapes" : nullptr;
}

// Edita el documento resuelto de `file` (sus registros planos) y lo guarda
// con su estructura (revision + 1). `resolved_out`: el texto resuelto nuevo.
bool editPrefabResolved(const std::filesystem::path& file, const std::function<bool(nlohmann::json& records)>& edit,
                        std::string* error, std::string* resolved_out);
// Quita de `file` sus diferencias para la entidad `source` (id resuelto) en
// `what` ("Componente|campo" o "#clave"; con "+Comp" / "-Comp", todas las de
// ese componente, tambien la contraria). Sin diferencias, no toca nada.
bool removeOwnPatches(const std::filesystem::path& file, const std::string& source, const std::string& what,
                      std::string* error);
// El registro de `source` como lo da su base o su anidado (sin las
// diferencias de `file`), con los ids de este prefab.
bool originRecord(const std::filesystem::path& file, const std::string& source, nlohmann::json& record,
                  PrefabOrigin* where, std::string* error);
// Pasa los ids de este prefab que haya en `value` a los del origen de `source`.
void toOriginSpace(const std::filesystem::path& file, const std::string& source, nlohmann::json& value);
// Los registros de `source` y de lo que cuelga de el tal como los da su base
// o su anidado (padres antes que hijos), con los ids de este prefab.
bool originSubtree(const std::filesystem::path& file, const std::string& source, nlohmann::json& records,
                   PrefabOrigin* where, std::string* error);
// Quita de `records` (registros planos) la entidad `id` y lo que cuelga de
// ella. Devuelve los ids quitados (vacio si no estaba).
std::vector<std::string> eraseSubtree(nlohmann::json& records, const std::string& id);

}  // namespace cramion::ecs::detail

#endif  // CRAMION_CORE_ECS_PREFAB_NESTING_H
