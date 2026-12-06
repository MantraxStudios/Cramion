// Pruebas de los prefabs (consola, sin GPU): crear un prefab desde una
// entidad, instanciarlo, cambios propios de cada instancia, aplicar una
// instancia al prefab y actualizar las demas, hijos anadidos y borrados,
// componentes anadidos, revertir, desempaquetar, guardar la escena y
// Scene.instantiate("Prefabs/...") desde la API de los scripts; prefabs
// anidados (3 niveles), variantes (y variantes de variantes), overrides que
// sobreviven a un cambio de la base, ciclos rechazados, paridad JSON /
// plantilla compilada y dependencias de los DataPacks. Devuelve 0 si todo va.

#include "CramionCore/asset/AssetDatabase.h"
#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/Blueprint.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/Prefab.h"
#include "CramionCore/ecs/PrefabSpawn.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/project/DataPack.h"
#include "CramionCore/scripting/NativeApi.h"
#include "CramionCore/scripting/Scripting.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

using namespace cramion;
using core::Vec3;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what) {
    ++checks;
    std::printf("  %s %s\n", condition ? "OK   " : "FALLO", what);
    if (!condition) ++failures;
}

ecs::Entity child(ecs::Entity e, const char* name) {
    for (const entt::entity c : e.children()) {
        const ecs::Entity x = e.world()->wrap(c);
        if (x.name() == name) return x;
    }
    return {};
}

// --- Anidados y variantes ---------------------------------------------------------

std::vector<ecs::Entity> subtreeOf(ecs::World& w, ecs::Entity root) {
    std::vector<ecs::Entity> out;
    std::vector<ecs::Entity> stack{root};
    while (!stack.empty()) {
        const ecs::Entity e = stack.back();
        stack.pop_back();
        out.push_back(e);
        const auto& children = e.children();
        for (auto it = children.rbegin(); it != children.rend(); ++it) stack.push_back(w.wrap(*it));
    }
    return out;
}

// El arbol como texto con los UUID de la copia cambiados por su orden.
std::string normalized(ecs::World& w, ecs::Entity root) {
    const std::vector<ecs::Entity> list = subtreeOf(w, root);
    std::string all;
    for (const ecs::Entity& e : list) all += ecs::serializeEntityRecord(w, e) + "\n";
    for (std::size_t i = 0; i < list.size(); ++i) {
        const std::string id = list[i].uuid().toString();
        const std::string tag = "#" + std::to_string(i);
        for (std::size_t at = all.find(id); at != std::string::npos; at = all.find(id, at + tag.size())) all.replace(at, id.size(), tag);
    }
    return all;
}

std::vector<ecs::Entity> named(ecs::World& w, ecs::Entity root, const std::string& name) {
    std::vector<ecs::Entity> out;
    for (const ecs::Entity e : subtreeOf(w, root)) {
        if (e.name() == name) out.push_back(e);
    }
    return out;
}

void locate(const std::vector<std::filesystem::path>& files) {
    std::vector<std::pair<Uuid, std::filesystem::path>> list;
    for (const auto& f : files) list.emplace_back(ecs::prefabUuid(ecs::readPrefabFileRaw(f)), f);
    ecs::setPrefabLocations(std::move(list));
}

int jsonCount(const std::string& text, const std::string& needle) {
    int n = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) ++n;
    return n;
}

void testNested(const std::filesystem::path& root) {
    std::printf("Prefabs anidados (3 niveles)\n");
    std::string error;
    cvar::Registry::instance().set("prefab.SaveNested", "true", &error, true);
    const std::filesystem::path rueda_file = root / "Prefabs" / "Rueda.crprefab";
    const std::filesystem::path eje_file = root / "Prefabs" / "Ejes" / "Eje.crprefab";
    const std::filesystem::path coche_file = root / "Prefabs" / "Coche.crprefab";

    ecs::World w;
    // Rueda > Tapa (luz); la rueda apunta a su tapa (referencia interna).
    ecs::Entity rueda = w.create("Rueda");
    rueda.add<physics::BoxCollider>().size = Vec3{1.0f, 1.0f, 0.2f};
    ecs::Entity tapa = w.create("Tapa", rueda);
    tapa.add<ecs::Light>().intensity = 1.0f;
    rueda.add<ecs::PhysBones>().colliders = {tapa.uuid()};
    check(ecs::createPrefab(w, rueda, rueda_file, &error), "crear Rueda");
    locate({rueda_file});

    // Eje con dos ruedas; la segunda con su propia intensidad (override anidado).
    ecs::Entity eje = w.create("Eje");
    ecs::Entity r1 = ecs::instantiatePrefab(w, rueda_file, eje);
    ecs::Entity r2 = ecs::instantiatePrefab(w, rueda_file, eje);
    r2.setLocalPosition(Vec3{2.0f, 0.0f, 0.0f});
    named(w, r2, "Tapa").front().get<ecs::Light>().intensity = 5.0f;
    check(ecs::createPrefab(w, eje, eje_file, &error), "crear Eje (con dos ruedas dentro)");
    const std::string eje_raw = ecs::readPrefabFileRaw(eje_file);
    check(jsonCount(eje_raw, "\"nestedPrefab\"") == 2 && eje_raw.find("\"Tapa\"") == std::string::npos &&
              eje_raw.find("\"path\": \"../Rueda.crprefab\"") != std::string::npos,
          "Eje guarda dos enlaces a Rueda (ruta relativa) y no copias");
    check(!r1.has<ecs::PrefabInstance>() && r1.get<ecs::PrefabLink>().source != r2.get<ecs::PrefabLink>().source,
          "las ruedas pasan a ser partes del Eje (ids derivados distintos)");
    locate({rueda_file, eje_file});

    // Coche con dos ejes (3 niveles).
    ecs::Entity coche = w.create("Coche");
    ecs::Entity e1 = ecs::instantiatePrefab(w, eje_file, coche);
    ecs::Entity e2 = ecs::instantiatePrefab(w, eje_file, coche);
    e2.setLocalPosition(Vec3{0.0f, 0.0f, 3.0f});
    check(e1.valid() && named(w, e1, "Tapa").size() == 2, "instanciar Eje resuelve sus ruedas");
    check(ecs::createPrefab(w, coche, coche_file, &error), "crear Coche (con dos ejes dentro)");
    locate({rueda_file, eje_file, coche_file});
    const std::string coche_raw = ecs::readPrefabFileRaw(coche_file);
    const std::string coche_text = ecs::readPrefabFile(coche_file);
    check(jsonCount(coche_raw, "\"nestedPrefab\"") == 2 && jsonCount(coche_text, "\"nestedPrefab\"") == 0 &&
              jsonCount(coche_text, "\"Tapa\"") == 4,
          "Coche: dos enlaces en disco; resuelto, cuatro ruedas planas");
    const auto deps = ecs::prefabDependencies(coche_file);
    check(deps.size() == 2, "prefabDependencies: Eje y Rueda");

    ecs::World scene;
    ecs::Entity car = ecs::instantiatePrefab(scene, coche_text);
    const auto tapas = named(scene, car, "Tapa");
    int boosted = 0;
    for (const ecs::Entity t : tapas) boosted += t.get<ecs::Light>().intensity == 5.0f ? 1 : 0;
    bool refs_ok = true;
    for (const ecs::Entity r : named(scene, car, "Rueda")) {
        const auto& colliders = r.get<ecs::PhysBones>().colliders;
        refs_ok = refs_ok && colliders.size() == 1 && colliders[0] == named(scene, r, "Tapa").front().uuid();
    }
    check(tapas.size() == 4 && boosted == 2 && refs_ok, "instancia del Coche: 4 ruedas, el override de cada eje y referencias a su propia tapa");
    const int car_revision = car.get<ecs::PrefabInstance>().revision;

    // Cambiar la Rueda se ve en Eje, en Coche y en la escena.
    ecs::World edit;
    ecs::Entity wheel = ecs::instantiatePrefab(edit, rueda_file);
    wheel.get<physics::BoxCollider>().size = Vec3{1.5f, 1.5f, 0.3f};
    named(edit, wheel, "Tapa").front().get<ecs::Light>().intensity = 2.0f;
    named(edit, wheel, "Tapa").front().get<ecs::Light>().range = 7.0f;
    check(!ecs::applyInstance(edit, wheel, rueda_file, &error).empty(), "aplicar un cambio a Rueda");
    const std::string coche_v2 = ecs::readPrefabFile(coche_file);
    check(ecs::prefabRevision(coche_v2) != car_revision, "la revision resuelta del Coche cambia (sin tocar su archivo)");
    const int synced = ecs::syncOutdatedInstances(scene, [&](const Uuid& id) { return id == ecs::prefabUuid(coche_v2) ? coche_v2 : std::string{}; });
    int big = 0;
    int kept = 0;
    int ranged = 0;
    for (const ecs::Entity r : named(scene, car, "Rueda")) big += r.get<physics::BoxCollider>().size.x == 1.5f ? 1 : 0;
    for (const ecs::Entity t : named(scene, car, "Tapa")) {
        const ecs::Light& l = t.get<ecs::Light>();
        kept += l.intensity == 5.0f ? 1 : 0;
        ranged += l.range == 7.0f ? 1 : 0;
        if (l.intensity != 5.0f && l.intensity != 2.0f) kept = -100;
    }
    check(synced == 1 && big == 4 && kept == 2 && ranged == 4,
          "la escena se pone al dia: las 4 ruedas cambian y el override del eje sobrevive");

    // Override en el Coche sobre una rueda anidada de 2 niveles, y guardar.
    ecs::World tab;
    ecs::Entity stage = ecs::instantiatePrefab(tab, coche_v2);
    const std::vector<ecs::Entity> stage_tapas = named(tab, stage, "Tapa");
    stage_tapas[0].get<ecs::Light>().color = Vec3{1.0f, 0.0f, 0.0f};
    ecs::Entity extra = tab.create("Faro", named(tab, stage, "Rueda")[0]);
    extra.add<ecs::Light>().intensity = 9.0f;
    const std::string coche_v3 = ecs::applyInstance(tab, stage, coche_file, &error);
    const std::string coche_raw3 = ecs::readPrefabFileRaw(coche_file);
    check(!coche_v3.empty() && jsonCount(coche_raw3, "\"nestedPrefab\"") == 2 && jsonCount(coche_raw3, "\"Tapa\"") == 0 &&
              coche_raw3.find("\"Faro\"") != std::string::npos && coche_raw3.find("\"patches\"") != std::string::npos,
          "guardar el Coche: siguen los enlaces, la diferencia y el hijo anadido como registro propio");
    const auto inherited = ecs::prefabInheritedOverrides(coche_file);
    const std::string tapa0 = stage_tapas[0].get<ecs::PrefabLink>().source;
    check(std::find(inherited.begin(), inherited.end(), tapa0 + "|Light|color") != inherited.end(),
          "prefabInheritedOverrides marca el color de esa tapa");
    const auto origin = ecs::prefabEntityOrigin(coche_file, tapa0);
    check(origin && !origin->variant_base && std::filesystem::equivalent(origin->file, eje_file), "prefabEntityOrigin: la tapa viene del Eje anidado");
    ecs::World again;
    ecs::Entity car3 = ecs::instantiatePrefab(again, coche_v3);
    check(named(again, car3, "Faro").size() == 1 && named(again, car3, "Tapa").size() == 4 &&
              normalized(again, car3) == normalized(tab, stage),
          "el Coche guardado vuelve a dar lo mismo");

    // Desvincular un eje: entidades propias, mismos ids.
    const std::string first_axle = named(again, car3, "Eje")[0].get<ecs::PrefabLink>().source;
    check(ecs::unlinkNestedPrefab(coche_file, first_axle, &error), "desvincular un eje anidado");
    ecs::World unlinked;
    ecs::Entity car4 = ecs::instantiatePrefab(unlinked, ecs::readPrefabFile(coche_file));
    car4.get<ecs::PrefabInstance>().revision = car3.get<ecs::PrefabInstance>().revision;
    check(jsonCount(ecs::readPrefabFileRaw(coche_file), "\"nestedPrefab\"") == 1 && normalized(unlinked, car4) == normalized(again, car3),
          "queda un enlace y el resultado no cambia");
    cvar::Registry::instance().set("prefab.SaveNested", "false", &error, true);
}

void testVariants(const std::filesystem::path& root) {
    std::printf("Variantes\n");
    std::string error;
    const std::filesystem::path base_file = root / "Prefabs" / "Orco.crprefab";
    const std::filesystem::path red_file = root / "Prefabs" / "OrcoRojo.crprefab";
    const std::filesystem::path boss_file = root / "Prefabs" / "Jefes" / "OrcoJefe.crprefab";
    ecs::World w;
    ecs::Entity orc = w.create("Orco");
    ecs::Light& light = orc.add<ecs::Light>();
    light.intensity = 10.0f;
    light.color = Vec3{1.0f, 1.0f, 1.0f};
    ecs::Entity weapon = w.create("Arma", orc);
    weapon.add<physics::BoxCollider>().size = Vec3{0.1f, 1.0f, 0.1f};
    check(ecs::createPrefab(w, orc, base_file, &error), "crear Orco");
    check(!ecs::createPrefabVariant(base_file, base_file, &error), "una variante de si mismo se rechaza");
    check(ecs::createPrefabVariant(base_file, red_file, &error) && ecs::prefabVariantBase(ecs::readPrefabFileRaw(red_file)) == ecs::prefabUuid(ecs::readPrefabFileRaw(base_file)),
          "crear la variante OrcoRojo");
    locate({base_file, red_file});
    ecs::Entity red = ecs::instantiatePrefab(w, red_file);
    check(red.valid() && red.get<ecs::Light>().intensity == 10.0f && named(w, red, "Arma").size() == 1, "una variante vacia es igual que su base");
    red.get<ecs::Light>().color = Vec3{1.0f, 0.0f, 0.0f};
    check(!ecs::applyInstance(w, red, red_file, &error).empty(), "aplicar el color rojo a la variante");
    const std::string red_raw = ecs::readPrefabFileRaw(red_file);
    check(red_raw.find("\"Arma\"") == std::string::npos && jsonCount(red_raw, "\"op\": \"set\"") == 1,
          "la variante guarda solo la diferencia (el color)");

    // Variante de variante con un hijo nuevo y su propia intensidad.
    std::filesystem::create_directories(boss_file.parent_path());
    check(ecs::createPrefabVariant(red_file, boss_file, &error), "crear OrcoJefe (variante de la variante)");
    locate({base_file, red_file, boss_file});
    ecs::Entity boss = ecs::instantiatePrefab(w, boss_file);
    boss.get<ecs::Light>().intensity = 20.0f;
    w.create("Corona", boss).add<physics::SphereCollider>();
    check(!ecs::applyInstance(w, boss, boss_file, &error).empty(), "aplicar al jefe");
    ecs::World scene;
    ecs::Entity boss_in_scene = ecs::instantiatePrefab(scene, ecs::readPrefabFile(boss_file));
    check(boss_in_scene.get<ecs::Light>().intensity == 20.0f && boss_in_scene.get<ecs::Light>().color.y == 0.0f &&
              named(scene, boss_in_scene, "Corona").size() == 1 && named(scene, boss_in_scene, "Arma").size() == 1,
          "el jefe: su intensidad, el rojo de su base y el arma de la base de su base");

    // La base cambia: lo no sobrescrito se propaga.
    ecs::Entity base_edit = ecs::instantiatePrefab(w, base_file);
    base_edit.get<ecs::Light>().intensity = 15.0f;
    base_edit.get<ecs::Light>().color = Vec3{0.0f, 1.0f, 0.0f};
    named(w, base_edit, "Arma").front().get<physics::BoxCollider>().size = Vec3{0.2f, 2.0f, 0.2f};
    check(!ecs::applyInstance(w, base_edit, base_file, &error).empty(), "cambiar Orco (intensidad, color y arma)");
    ecs::World check_world;
    ecs::Entity red2 = ecs::instantiatePrefab(check_world, ecs::readPrefabFile(red_file));
    check(red2.get<ecs::Light>().intensity == 15.0f && red2.get<ecs::Light>().color.x == 1.0f && red2.get<ecs::Light>().color.y == 0.0f,
          "OrcoRojo hereda la intensidad nueva y conserva su rojo (override que sobrevive)");
    const std::string boss_text = ecs::readPrefabFile(boss_file);
    const int synced = ecs::syncOutdatedInstances(scene, [&](const Uuid& id) { return id == ecs::prefabUuid(boss_text) ? boss_text : std::string{}; });
    check(synced == 1 && boss_in_scene.get<ecs::Light>().intensity == 20.0f && boss_in_scene.get<ecs::Light>().color.x == 1.0f &&
              boss_in_scene.get<ecs::Light>().color.y == 0.0f &&
              named(scene, boss_in_scene, "Arma").front().get<physics::BoxCollider>().size.y == 2.0f,
          "la instancia del jefe en la escena recibe el arma nueva y conserva lo suyo");

    // Aplicar / revertir un override suelto (a la variante y a la base).
    ecs::Entity red_inst = ecs::instantiatePrefab(scene, ecs::readPrefabFile(red_file));
    red_inst.get<ecs::Light>().range = 50.0f;
    red_inst.get<ecs::Light>().intensity = 3.0f;
    ecs::recordOverrides(scene, red_inst, ecs::readPrefabFile(red_file));
    const std::string src = red_inst.get<ecs::PrefabLink>().source;
    const auto& ov = red_inst.get<ecs::PrefabInstance>().overrides;
    check(ov.size() == 2, "dos cambios propios en la instancia de OrcoRojo");
    check(ecs::revertOverride(scene, red_inst, src + "|Light|intensity", ecs::readPrefabFile(red_file)) &&
              red_inst.get<ecs::Light>().intensity == 15.0f && red_inst.get<ecs::Light>().range == 50.0f,
          "revertir un override: vuelve al valor del prefab y el otro se queda");
    const std::string to_base = ecs::applyOverride(scene, red_inst, src + "|Light|range", red_file, /*to_base=*/true, &error);
    ecs::World fresh;
    ecs::Entity orc3 = ecs::instantiatePrefab(fresh, ecs::readPrefabFile(base_file));
    check(!to_base.empty() && orc3.get<ecs::Light>().range == 50.0f && red_inst.get<ecs::PrefabInstance>().overrides.empty(),
          "aplicar un override a la base: el Orco lo recibe");
    red_inst.get<ecs::Light>().color = Vec3{0.0f, 0.0f, 1.0f};
    const std::string to_variant = ecs::applyOverride(scene, red_inst, src + "|Light|color", red_file, false, &error);
    ecs::Entity red4 = ecs::instantiatePrefab(fresh, to_variant);
    check(!to_variant.empty() && red4.get<ecs::Light>().color.z == 1.0f && orc3.get<ecs::Light>().color.z == 0.0f,
          "aplicar un override a este prefab (la variante) no toca la base");

    // En la pestana del prefab: revertir la diferencia de la variante.
    ecs::World tab;
    ecs::Entity stage = ecs::instantiatePrefab(tab, ecs::readPrefabFile(red_file));
    const auto inherited = ecs::prefabInheritedOverrides(red_file);
    const std::string key = stage.get<ecs::PrefabLink>().source + "|Light|color";
    check(std::find(inherited.begin(), inherited.end(), key) != inherited.end() &&
              ecs::revertInheritedOverride(tab, stage, key, red_file) && stage.get<ecs::Light>().color.y == 1.0f,
          "pestana del prefab: el color sale como override y revertirlo pone el de la base");

    // Desvincular la variante: prefab normal con lo mismo.
    const auto shape = [&](ecs::Entity e) {
        e.get<ecs::PrefabInstance>().revision = 0;
        return normalized(fresh, e);
    };
    const std::string before = shape(ecs::instantiatePrefab(fresh, ecs::readPrefabFile(boss_file)));
    check(ecs::detachPrefabVariant(boss_file, &error) && ecs::prefabVariantBase(ecs::readPrefabFileRaw(boss_file)) == Uuid{},
          "desvincular OrcoJefe de su base");
    check(shape(ecs::instantiatePrefab(fresh, ecs::readPrefabFile(boss_file))) == before, "y da lo mismo que antes");

    // Variante creada desde una instancia con cambios.
    ecs::Entity green = ecs::instantiatePrefab(w, base_file);
    green.get<ecs::Light>().color = Vec3{0.0f, 0.5f, 0.0f};
    const std::filesystem::path green_file = root / "Prefabs" / "OrcoVerde.crprefab";
    const std::string green_text = ecs::createVariantFromInstance(w, green, base_file, green_file, &error);
    check(!green_text.empty() && ecs::prefabVariantBase(ecs::readPrefabFileRaw(green_file)).valid() &&
              green.get<ecs::PrefabInstance>().prefab.uuid == ecs::prefabUuid(green_text) && green.get<ecs::PrefabInstance>().overrides.empty(),
          "crear variante desde una instancia: la instancia pasa a la variante");
}

void testCycles(const std::filesystem::path& root) {
    std::printf("Ciclos\n");
    std::string error;
    // A variante de B y B variante de A (a mano).
    const std::filesystem::path a = root / "Prefabs" / "CicloA.crprefab";
    const std::filesystem::path b = root / "Prefabs" / "CicloB.crprefab";
    const std::string ua = Uuid::generate().toString();
    const std::string ub = Uuid::generate().toString();
    const auto write = [](const std::filesystem::path& f, const std::string& text) {
        std::ofstream out(f, std::ios::binary);
        out << text;
    };
    write(a, "{\"format\":\"CramionPrefab\",\"version\":1,\"uuid\":\"" + ua + "\",\"name\":\"A\",\"revision\":1,\"variantOf\":{\"uuid\":\"" + ub +
                 "\",\"path\":\"CicloB.crprefab\"},\"patches\":[],\"entities\":[]}");
    write(b, "{\"format\":\"CramionPrefab\",\"version\":1,\"uuid\":\"" + ub + "\",\"name\":\"B\",\"revision\":1,\"variantOf\":{\"uuid\":\"" + ua +
                 "\",\"path\":\"CicloA.crprefab\"},\"patches\":[],\"entities\":[]}");
    ecs::World w;
    std::string why;
    const std::string resolved = ecs::resolvePrefabText(ecs::readPrefabFileRaw(a), a, &why);
    check(resolved.empty() && why.find("ciclo") != std::string::npos && !ecs::instantiatePrefab(w, a).valid(),
          "variantes en circulo: se rechaza (texto vacio, sin instancia)");

    // Meter un Coche dentro de su propia Rueda y aplicar: ciclo.
    cvar::Registry::instance().set("prefab.SaveNested", "true", &error, true);
    const std::filesystem::path rueda_file = root / "Prefabs" / "Rueda.crprefab";
    const std::filesystem::path coche_file = root / "Prefabs" / "Coche.crprefab";
    locate({rueda_file, root / "Prefabs" / "Ejes" / "Eje.crprefab", coche_file});
    const std::string rueda_before = ecs::readPrefabFileRaw(rueda_file);
    ecs::Entity wheel = ecs::instantiatePrefab(w, rueda_file);
    ecs::instantiatePrefab(w, coche_file, wheel);
    error.clear();
    const std::string out = ecs::applyInstance(w, wheel, rueda_file, &error);
    check(out.empty() && error.find("ciclo") != std::string::npos && ecs::readPrefabFileRaw(rueda_file) == rueda_before,
          "un prefab dentro de si mismo (a traves de otros): se rechaza y el archivo no cambia");
    cvar::Registry::instance().set("prefab.SaveNested", "false", &error, true);
}

void testParity(const std::filesystem::path& root) {
    std::printf("Paridad JSON / plantilla compilada / por tandas\n");
    const std::filesystem::path pf = root / "Prefabs";
    locate({pf / "Rueda.crprefab", pf / "Ejes" / "Eje.crprefab", pf / "Coche.crprefab", pf / "Orco.crprefab", pf / "OrcoRojo.crprefab",
            pf / "Jefes" / "OrcoJefe.crprefab", pf / "OrcoVerde.crprefab"});
    for (const char* name : {"Coche.crprefab", "OrcoRojo.crprefab", "Jefes/OrcoJefe.crprefab", "OrcoVerde.crprefab"}) {
        const std::filesystem::path f = root / "Prefabs" / name;
        const std::string text = ecs::readPrefabFile(f);
        ecs::World w;
        const ecs::Entity by_json = ecs::instantiatePrefab(w, text);
        const auto prefab = ecs::compilePrefabTemplate(text);
        const ecs::Entity by_template = prefab ? ecs::instantiatePrefabTemplate(w, *prefab) : ecs::Entity{};
        // Con el texto sin resolver tambien (parsePrefabDocument lo resuelve).
        const auto raw_template = ecs::compilePrefabTemplate(ecs::readPrefabFileRaw(f));
        ecs::PrefabSpawn spawn(raw_template);
        while (raw_template && !spawn.step(w, 100.0)) {
        }
        const ecs::Entity by_raw = ecs::instantiatePrefab(w, ecs::readPrefabFileRaw(f));
        const std::string a = by_json.valid() ? normalized(w, by_json) : std::string{};
        const bool same = by_json.valid() && by_template.valid() && spawn.root().valid() && by_raw.valid() &&
                          a == normalized(w, by_template) && a == normalized(w, spawn.root()) && a == normalized(w, by_raw);
        std::string what = std::string("mismo resultado por JSON, plantilla, tandas y texto sin resolver: ") + name;
        check(same, what.c_str());
    }
}

void testDataPack(const std::filesystem::path& root) {
    std::printf("DataPacks\n");
    assets::AssetDatabase database;
    database.open(root);
    const auto collection = project::collectDependencies({root / "Prefabs" / "Coche.crprefab", root / "Prefabs" / "OrcoRojo.crprefab"}, root, database);
    bool eje = false;
    bool rueda = false;
    bool orco = false;
    for (const auto& f : collection.files) {
        eje = eje || f.filename() == "Eje.crprefab";
        rueda = rueda || f.filename() == "Rueda.crprefab";
        orco = orco || f.filename() == "Orco.crprefab";
    }
    check(eje && rueda && orco, "el DataPack de Coche y OrcoRojo incluye Eje, Rueda y Orco");
}

// Revision: lo que se arreglo despues de la primera entrega.
void testReview(const std::filesystem::path& root) {
    std::printf("Revision\n");
    std::string error;
    const std::filesystem::path pf = root / "Prefabs";
    locate({pf / "Rueda.crprefab", pf / "Ejes" / "Eje.crprefab", pf / "Coche.crprefab", pf / "Orco.crprefab", pf / "OrcoRojo.crprefab",
            pf / "OrcoVerde.crprefab"});

    // Un ciclo detras de otra instancia que si se podia enlazar: la instancia
    // se queda como estaba (antes, la primera ya habia perdido su enlace).
    cvar::Registry::instance().set("prefab.SaveNested", "true", &error, true);
    {
        ecs::World w;
        ecs::Entity wheel = ecs::instantiatePrefab(w, pf / "Rueda.crprefab");
        ecs::Entity orc = ecs::instantiatePrefab(w, pf / "Orco.crprefab", wheel);
        ecs::instantiatePrefab(w, pf / "Coche.crprefab", wheel);
        const std::string orc_source = orc.get<ecs::PrefabLink>().source;
        const std::string before = ecs::readPrefabFileRaw(pf / "Rueda.crprefab");
        error.clear();
        check(ecs::applyInstance(w, wheel, pf / "Rueda.crprefab", &error).empty() && error.find("ciclo") != std::string::npos &&
                  orc.has<ecs::PrefabInstance>() && orc.get<ecs::PrefabLink>().source == orc_source &&
                  ecs::readPrefabFileRaw(pf / "Rueda.crprefab") == before,
              "ciclo rechazado: las instancias de dentro no se tocan (ni la que iba antes)");
    }
    cvar::Registry::instance().set("prefab.SaveNested", "false", &error, true);

    // Base perdida: ni se instancia ni se sincroniza con el texto sin resolver.
    {
        const std::filesystem::path lost = pf / "SinBase.crprefab";
        std::ofstream(lost, std::ios::binary)
            << "{\"format\":\"CramionPrefab\",\"version\":1,\"uuid\":\"" << Uuid::generate().toString()
            << "\",\"name\":\"SinBase\",\"revision\":1,\"variantOf\":{\"uuid\":\"" << Uuid::generate().toString()
            << "\",\"path\":\"NoEsta.crprefab\"},\"patches\":[],\"entities\":[{\"uuid\":\"" << Uuid::generate().toString()
            << "\",\"name\":\"Suelto\",\"parent\":null,\"components\":{}}]}";
        const std::string raw = ecs::readPrefabFileRaw(lost);
        ecs::World w;
        check(ecs::readPrefabFile(lost).empty() && !ecs::instantiatePrefab(w, raw).valid() && ecs::compilePrefabTemplate(raw) == nullptr,
              "variante sin base: no se instancia (ni por JSON ni por plantilla)");
        ecs::Entity red = ecs::instantiatePrefab(w, pf / "OrcoRojo.crprefab");
        const std::size_t parts = subtreeOf(w, red).size();
        ecs::syncInstance(w, red, raw);
        check(red.valid() && subtreeOf(w, red).size() == parts && parts > 1, "sincronizar con un texto que no se resuelve no borra nada");
    }

    // Escribir los datos de Blueprint en una variante no la aplana.
    {
        ecs::BlueprintInfo info;
        info.description = "variante con datos de Blueprint";
        check(ecs::writeBlueprintInfo(pf / "OrcoRojo.crprefab", info, &error), "writeBlueprintInfo en una variante");
        const std::string raw = ecs::readPrefabFileRaw(pf / "OrcoRojo.crprefab");
        check(ecs::prefabVariantBase(raw).valid() && raw.find("\"Arma\"") == std::string::npos && !ecs::readPrefabFile(pf / "OrcoRojo.crprefab").empty(),
              "la variante sigue siendo variante (sin copiar las entidades de la base)");
    }

    // Consultas del editor sobre un prefab de siempre: nada (sin parsearlo).
    check(!ecs::prefabEntityOrigin(pf / "Farola.crprefab", "x") && ecs::prefabInheritedOverrides(pf / "Farola.crprefab").empty() &&
              ecs::prefabDependencies(pf / "Farola.crprefab").empty(),
          "origen, diferencias y dependencias de un prefab plano: vacios");
}

void testFlatUnchanged(const std::filesystem::path& root) {
    std::printf("Retrocompatibilidad\n");
    const std::filesystem::path f = root / "Prefabs" / "Farola.crprefab";
    const std::string raw = ecs::readPrefabFileRaw(f);
    check(!raw.empty() && ecs::readPrefabFile(f) == raw && ecs::resolvePrefabText(raw) == raw && !ecs::prefabNeedsResolve(raw),
          "un prefab de siempre se lee tal cual (sin parsear de mas)");
}

// MeshRenderer.blend_shapes vacia no se escribe (las escenas y prefabs de
// antes quedan igual): sin la clave, la lista vacia al comparar, sincronizar,
// revertir y guardar las diferencias de una variante.
void testBlendShapeWeights(const std::filesystem::path& root) {
    std::printf("Pesos de las formas de mezcla (lista que no se escribe vacia)\n");
    std::string error;
    const std::filesystem::path file = root / "Prefabs" / "Cara.crprefab";
    const std::filesystem::path variant_file = root / "Prefabs" / "CaraSeria.crprefab";
    using Weight = ecs::MeshRenderer::BlendShapeWeight;
    const auto weights = [](ecs::Entity e) -> std::vector<Weight>& { return e.get<ecs::MeshRenderer>().blend_shapes; };
    ecs::World w;
    ecs::Entity face = w.create("Cara");
    face.add<ecs::MeshRenderer>().blend_shapes.push_back(Weight{"Blink", 1.0f, -1});
    check(ecs::createPrefab(w, face, file, &error), "crear Cara (con un peso)");
    const std::string v1 = ecs::readPrefabFile(file);
    ecs::Entity a = ecs::instantiatePrefab(w, file);
    ecs::Entity b = ecs::instantiatePrefab(w, file);
    ecs::recordOverrides(w, a, v1);
    check(weights(a).size() == 1 && a.get<ecs::PrefabInstance>().overrides.empty(), "la instancia trae el peso del prefab");

    // A se queda sin pesos: es un cambio propio (antes no se veia).
    weights(a).clear();
    ecs::recordOverrides(w, a, v1);
    const std::vector<std::string> cleared = a.get<ecs::PrefabInstance>().overrides;
    check(cleared.size() == 1 && cleared[0].ends_with("|MeshRenderer|blend_shapes"), "quitarle todos los pesos es un cambio propio");
    ecs::syncInstance(w, a, v1);
    check(weights(a).empty(), "sincronizar lo respeta");
    check(!cleared.empty() && ecs::revertOverride(w, a, cleared[0], v1) && weights(a).size() == 1 && weights(a)[0].name == "Blink",
          "revertirlo devuelve el peso del prefab");

    // El prefab se queda sin pesos: las instancias sin cambio propio los pierden.
    weights(b).clear();
    const std::string v2 = ecs::applyInstance(w, b, file, &error);
    check(!v2.empty() && v2.find("blend_shapes") == std::string::npos, "el prefab sin pesos no escribe la lista");
    ecs::syncInstance(w, a, v2);
    ecs::recordOverrides(w, a, v2);
    check(weights(a).empty() && a.get<ecs::PrefabInstance>().overrides.empty(),
          "la otra instancia los pierde (y no se quedan como cambio propio)");

    // Pesos propios contra un prefab sin pesos: revertir los quita.
    weights(a).push_back(Weight{"Open", 0.5f, -1});
    ecs::recordOverrides(w, a, v2);
    const std::vector<std::string> own = a.get<ecs::PrefabInstance>().overrides;
    check(own.size() == 1 && ecs::revertOverride(w, a, own[0], v2) && weights(a).empty(),
          "revertir los pesos propios contra un prefab sin pesos los quita");
    ecs::recordOverrides(w, a, v2);
    check(a.get<ecs::PrefabInstance>().overrides.empty(), "y no vuelven a salir como cambio propio");

    // Variante sin los pesos de su base: una diferencia con la lista vacia.
    weights(b).push_back(Weight{"Blink", 1.0f, -1});
    check(!ecs::applyInstance(w, b, file, &error).empty() && ecs::createPrefabVariant(file, variant_file, &error),
          "Cara otra vez con su peso, y su variante CaraSeria");
    locate({file, variant_file});
    ecs::Entity serious = ecs::instantiatePrefab(w, variant_file);
    check(serious.valid() && weights(serious).size() == 1, "la variante vacia trae el peso de la base");
    weights(serious).clear();
    check(!ecs::applyInstance(w, serious, variant_file, &error).empty(), "aplicar la variante sin pesos");
    ecs::World check_world;
    ecs::Entity serious2 = ecs::instantiatePrefab(check_world, ecs::readPrefabFile(variant_file));
    ecs::Entity face2 = ecs::instantiatePrefab(check_world, ecs::readPrefabFile(file));
    check(serious2.valid() && weights(serious2).empty() && face2.valid() && weights(face2).size() == 1,
          "la variante guarda que no tiene pesos (y la base sigue con el suyo)");
}

// --- Segunda tanda: cambios de estructura sueltos, pestana en vivo, cambiar
// la base, anidar desde fuera y caches con hijos editados fuera del motor ---

bool hasKey(const std::vector<std::string>& keys, const std::string& key) {
    return std::find(keys.begin(), keys.end(), key) != keys.end();
}

void testStructuralOverrides(const std::filesystem::path& root) {
    std::printf("Cambios de estructura sueltos (componentes y entidades)\n");
    std::string error;
    const std::filesystem::path pf = root / "Prefabs" / "Estructura";
    std::filesystem::create_directories(pf);
    const std::filesystem::path base_file = pf / "Torre.crprefab";
    const std::filesystem::path variant_file = pf / "TorreRoja.crprefab";
    {
        ecs::World w;
        ecs::Entity tower = w.create("Torre");
        tower.add<ecs::Light>().intensity = 4.0f;
        ecs::Entity top = w.create("Almena", tower);
        top.add<physics::BoxCollider>();
        w.create("Bandera", top).add<physics::SphereCollider>();
        w.create("Puerta", tower).add<physics::BoxCollider>();
        check(ecs::createPrefab(w, tower, base_file, &error), "crear Torre (Almena > Bandera, Puerta)");
    }
    check(ecs::createPrefabVariant(base_file, variant_file, &error), "crear la variante TorreRoja");
    locate({base_file, variant_file});

    // Claves por partes.
    const auto k1 = ecs::parsePrefabOverrideKey("a|-");
    const auto k2 = ecs::parsePrefabOverrideKey("a|+Light");
    const auto k3 = ecs::parsePrefabOverrideKey("a|-Light");
    const auto k4 = ecs::parsePrefabOverrideKey("a|Light|range");
    const auto k5 = ecs::parsePrefabOverrideKey("a|#tag");
    check(k1 && k1->kind == ecs::PrefabOverrideKey::Kind::RemovedEntity && k2 && k2->kind == ecs::PrefabOverrideKey::Kind::AddedComponent &&
              k2->component == "Light" && k3 && k3->kind == ecs::PrefabOverrideKey::Kind::RemovedComponent && k4 &&
              k4->kind == ecs::PrefabOverrideKey::Kind::Field && k4->field == "range" && k5 && k5->kind == ecs::PrefabOverrideKey::Kind::Info &&
              !ecs::parsePrefabOverrideKey("sinbarra"),
          "parsePrefabOverrideKey distingue campo, info, componente anadido/quitado y entidad borrada");

    ecs::World scene;
    const auto make = [&](const std::filesystem::path& f) {
        ecs::Entity e = ecs::instantiatePrefab(scene, ecs::readPrefabFile(f));
        return e;
    };
    // Instancia con: Almena borrada, Light quitada de la raiz, SphereCollider anadido a la Puerta.
    ecs::Entity inst = make(base_file);
    ecs::Entity top = named(scene, inst, "Almena").front();
    ecs::Entity door = named(scene, inst, "Puerta").front();
    const std::string top_id = top.get<ecs::PrefabLink>().source;
    const std::string flag_id = named(scene, inst, "Bandera").front().get<ecs::PrefabLink>().source;
    const std::string door_id = door.get<ecs::PrefabLink>().source;
    const std::string root_id = inst.get<ecs::PrefabLink>().source;
    scene.destroy(top);
    inst.remove<ecs::Light>();
    door.add<physics::SphereCollider>().radius = 2.0f;
    const std::string base_text = ecs::readPrefabFile(base_file);
    ecs::recordOverrides(scene, inst, base_text);
    const auto& ov = inst.get<ecs::PrefabInstance>().overrides;
    check(hasKey(ov, top_id + "|-") && hasKey(ov, flag_id + "|-") && hasKey(ov, root_id + "|-Light") &&
              hasKey(ov, door_id + "|+SphereCollider"),
          "la instancia apunta la entidad borrada (y su hijo), el componente quitado y el anadido");

    // Revertir uno a uno.
    check(ecs::revertOverride(scene, inst, door_id + "|+SphereCollider", base_text) && !door.has<physics::SphereCollider>() &&
              !hasKey(inst.get<ecs::PrefabInstance>().overrides, door_id + "|+SphereCollider"),
          "revertir un componente anadido lo quita");
    check(ecs::revertOverride(scene, inst, root_id + "|-Light", base_text) && inst.has<ecs::Light>() &&
              inst.get<ecs::Light>().intensity == 4.0f,
          "revertir un componente quitado lo vuelve a poner con los valores del prefab");
    check(ecs::revertOverride(scene, inst, top_id + "|-", base_text) && named(scene, inst, "Almena").size() == 1 &&
              named(scene, inst, "Bandera").size() == 1 && inst.get<ecs::PrefabInstance>().overrides.empty(),
          "revertir una entidad borrada la recrea con lo que colgaba de ella");

    // Aplicar uno a uno al prefab.
    ecs::Entity inst2 = make(base_file);
    named(scene, inst2, "Puerta").front().add<physics::SphereCollider>().radius = 3.0f;
    scene.destroy(named(scene, inst2, "Almena").front());
    ecs::recordOverrides(scene, inst2, base_text);
    const std::string t1 = ecs::applyOverride(scene, inst2, door_id + "|+SphereCollider", base_file, false, &error);
    ecs::World check1;
    ecs::Entity fresh1 = ecs::instantiatePrefab(check1, t1);
    check(!t1.empty() && named(check1, fresh1, "Puerta").front().has<physics::SphereCollider>() &&
              named(check1, fresh1, "Puerta").front().get<physics::SphereCollider>().radius == 3.0f &&
              named(check1, fresh1, "Almena").size() == 1,
          "aplicar un componente anadido: el prefab lo gana (y la Almena sigue)");
    const std::string t2 = ecs::applyOverride(scene, inst2, top_id + "|-", base_file, false, &error);
    ecs::World check2;
    ecs::Entity fresh2 = ecs::instantiatePrefab(check2, t2);
    check(!t2.empty() && named(check2, fresh2, "Almena").empty() && named(check2, fresh2, "Bandera").empty() &&
              inst2.get<ecs::PrefabInstance>().overrides.empty() && inst2.get<ecs::PrefabInstance>().revision == ecs::prefabRevision(t2),
          "aplicar una entidad borrada: sale del prefab con sus hijos y la instancia queda al dia");
    error.clear();
    check(ecs::applyOverride(scene, inst2, root_id + "|-", base_file, false, &error).empty() && !error.empty(),
          "la raiz no se puede borrar del prefab (ni esta borrada)");

    // Variante: quitar la Puerta y un componente y aplicarlo a la base.
    ecs::Entity red = make(variant_file);
    ecs::Entity red_door = named(scene, red, "Puerta").front();
    red_door.remove<physics::BoxCollider>();
    const std::string variant_text = ecs::readPrefabFile(variant_file);
    ecs::recordOverrides(scene, red, variant_text);
    const std::string t3 = ecs::applyOverride(scene, red, door_id + "|-BoxCollider", variant_file, /*to_base=*/true, &error);
    ecs::World check3;
    ecs::Entity base_now = ecs::instantiatePrefab(check3, ecs::readPrefabFile(base_file));
    check(!t3.empty() && !named(check3, base_now, "Puerta").front().has<physics::BoxCollider>() &&
              ecs::readPrefabFileRaw(variant_file).find("removeComponent") == std::string::npos,
          "aplicar a la base un componente quitado: la base lo pierde y la variante no guarda la diferencia");
    scene.destroy(named(scene, red, "Puerta").front());
    ecs::recordOverrides(scene, red, ecs::readPrefabFile(variant_file));
    const std::string t4 = ecs::applyOverride(scene, red, door_id + "|-", variant_file, false, &error);
    ecs::World check4;
    ecs::Entity red_now = ecs::instantiatePrefab(check4, t4);
    ecs::Entity base_again = ecs::instantiatePrefab(check4, ecs::readPrefabFile(base_file));
    check(!t4.empty() && named(check4, red_now, "Puerta").empty() && named(check4, base_again, "Puerta").size() == 1 &&
              ecs::readPrefabFileRaw(variant_file).find("removeEntity") != std::string::npos,
          "aplicar a la variante una entidad borrada: diferencia removeEntity, la base la conserva");
}

// Revision: aplicar a la base un componente que la variante quita (o anade)
// no debe dejar en la variante la diferencia contraria (la instancia seguiria
// marcada y la variante no heredaria lo aplicado).
void testStructuralToBaseClearsVariant(const std::filesystem::path& root) {
    std::printf("Aplicar a la base cambios de estructura que la variante ya tenia\n");
    std::string error;
    const std::filesystem::path pf = root / "Prefabs" / "EstructuraBase";
    std::filesystem::create_directories(pf);
    const std::filesystem::path base_file = pf / "Faro.crprefab";
    const std::filesystem::path variant_file = pf / "FaroViejo.crprefab";
    {
        ecs::World w;
        ecs::Entity faro = w.create("Faro");
        w.create("Lampara", faro).add<physics::SphereCollider>().radius = 1.0f;
        w.create("Puerta", faro);
        check(ecs::createPrefab(w, faro, base_file, &error), "crear Faro (Lampara con SphereCollider, Puerta sin nada)");
    }
    check(ecs::createPrefabVariant(base_file, variant_file, &error), "crear la variante FaroViejo");
    locate({base_file, variant_file});

    // La variante quita el SphereCollider de la Lampara y anade un BoxCollider a la Puerta.
    ecs::World scene;
    {
        ecs::Entity v = ecs::instantiatePrefab(scene, ecs::readPrefabFile(variant_file));
        ecs::Entity lamp = named(scene, v, "Lampara").front();
        ecs::Entity door = named(scene, v, "Puerta").front();
        const std::string lamp_id = lamp.get<ecs::PrefabLink>().source;
        const std::string door_id = door.get<ecs::PrefabLink>().source;
        lamp.remove<physics::SphereCollider>();
        door.add<physics::BoxCollider>();
        ecs::recordOverrides(scene, v, ecs::readPrefabFile(variant_file));
        check(!ecs::applyOverride(scene, v, lamp_id + "|-SphereCollider", variant_file, false, &error).empty() &&
                  !ecs::applyOverride(scene, v, door_id + "|+BoxCollider", variant_file, false, &error).empty(),
              "la variante guarda las dos diferencias");
        const std::string raw = ecs::readPrefabFileRaw(variant_file);
        check(raw.find("removeComponent") != std::string::npos && raw.find("addComponent") != std::string::npos,
              "como removeComponent y addComponent");
        scene.destroy(v);
    }

    // Una instancia de la variante devuelve el SphereCollider (radio 5) y quita el BoxCollider.
    ecs::Entity inst = ecs::instantiatePrefab(scene, ecs::readPrefabFile(variant_file));
    ecs::Entity lamp = named(scene, inst, "Lampara").front();
    ecs::Entity door = named(scene, inst, "Puerta").front();
    const std::string lamp_id = lamp.get<ecs::PrefabLink>().source;
    const std::string door_id = door.get<ecs::PrefabLink>().source;
    check(!lamp.has<physics::SphereCollider>() && door.has<physics::BoxCollider>(), "la instancia nace como la variante");
    lamp.add<physics::SphereCollider>().radius = 5.0f;
    door.remove<physics::BoxCollider>();
    ecs::recordOverrides(scene, inst, ecs::readPrefabFile(variant_file));
    check(hasKey(inst.get<ecs::PrefabInstance>().overrides, lamp_id + "|+SphereCollider") &&
              hasKey(inst.get<ecs::PrefabInstance>().overrides, door_id + "|-BoxCollider"),
          "la instancia apunta el componente devuelto y el quitado");

    const std::string t1 = ecs::applyOverride(scene, inst, lamp_id + "|+SphereCollider", variant_file, /*to_base=*/true, &error);
    const std::string t2 = ecs::applyOverride(scene, inst, door_id + "|-BoxCollider", variant_file, /*to_base=*/true, &error);
    const std::string raw = ecs::readPrefabFileRaw(variant_file);
    check(!t1.empty() && !t2.empty() && raw.find("removeComponent") == std::string::npos && raw.find("addComponent") == std::string::npos,
          "aplicar a la base quita de la variante la diferencia contraria (removeComponent / addComponent)");
    ecs::World check1;
    ecs::Entity base_now = ecs::instantiatePrefab(check1, ecs::readPrefabFile(base_file));
    ecs::Entity variant_now = ecs::instantiatePrefab(check1, ecs::readPrefabFile(variant_file));
    const ecs::Entity base_lamp = named(check1, base_now, "Lampara").front();
    const ecs::Entity variant_lamp = named(check1, variant_now, "Lampara").front();
    check(base_lamp.has<physics::SphereCollider>() && base_lamp.get<physics::SphereCollider>().radius == 5.0f &&
              variant_lamp.has<physics::SphereCollider>() && variant_lamp.get<physics::SphereCollider>().radius == 5.0f,
          "la base gana el componente con los valores de la instancia y la variante lo hereda");
    check(!named(check1, base_now, "Puerta").front().has<physics::BoxCollider>() &&
              !named(check1, variant_now, "Puerta").front().has<physics::BoxCollider>(),
          "el componente que solo anadia la variante desaparece de las dos");
    ecs::recordOverrides(scene, inst, ecs::readPrefabFile(variant_file));
    check(inst.get<ecs::PrefabInstance>().overrides.empty(), "y la instancia queda sin cambios propios");
}

void testStageLive(const std::filesystem::path& root) {
    std::printf("Pestana del prefab: marcas en vivo y estructura\n");
    std::string error;
    const std::filesystem::path pf = root / "Prefabs" / "Estructura";
    const std::filesystem::path base_file = pf / "Torre.crprefab";
    const std::filesystem::path variant_file = pf / "TorreRoja.crprefab";
    locate({base_file, variant_file});
    check(ecs::parsePrefabBaseline(pf / ".." / "Farola.crprefab") == nullptr, "un prefab de siempre no tiene linea base");
    const auto baseline = ecs::parsePrefabBaseline(variant_file);
    check(baseline != nullptr && ecs::parsePrefabBaseline(variant_file) == baseline, "linea base de la variante (y en cache)");
    if (baseline == nullptr) return;

    ecs::World tab;
    ecs::Entity stage = ecs::instantiatePrefab(tab, ecs::readPrefabFile(variant_file));
    const std::string root_id = stage.get<ecs::PrefabLink>().source;
    // Lo guardado: la Puerta borrada (diferencia de la variante).
    const auto saved = ecs::prefabStageOverrides(tab, stage, *baseline);
    std::string door_id;
    for (const std::string& k : saved) {
        if (k.size() > 2 && k.compare(k.size() - 2, 2, "|-") == 0) door_id = k.substr(0, k.size() - 2);
    }
    check(!door_id.empty() && ecs::prefabRecordName(*baseline, door_id) == "Puerta", "en vivo: la Puerta borrada sale como diferencia");
    check(ecs::prefabRecordParent(*baseline, door_id) == root_id && ecs::findPrefabRecord(*baseline, "Puerta") == door_id &&
              ecs::findPrefabRecord(*baseline, door_id) == door_id && ecs::findPrefabRecord(*baseline, "NoEsta").empty() &&
              ecs::prefabRecordParent(*baseline, root_id).empty(),
          "nombre y padre de la entidad borrada (para el Inspector) y busqueda por id o nombre");
    // Cambios sin guardar: un campo y un componente anadido.
    stage.get<ecs::Light>().range = 77.0f;
    stage.add<physics::SphereCollider>();
    const auto live = ecs::prefabStageOverrides(tab, stage, *baseline);
    check(hasKey(live, root_id + "|Light|range") && hasKey(live, root_id + "|+SphereCollider") &&
              !hasKey(ecs::prefabInheritedOverrides(variant_file), root_id + "|Light|range"),
          "en vivo: el campo y el componente aun sin guardar ya salen (las guardadas no)");
    check(ecs::revertInheritedOverride(tab, stage, root_id + "|+SphereCollider", variant_file) && !stage.has<physics::SphereCollider>(),
          "revertir en la pestana un componente anadido lo quita");
    check(ecs::revertInheritedOverride(tab, stage, door_id + "|-", variant_file) && named(tab, stage, "Puerta").size() == 1 &&
              !hasKey(ecs::prefabStageOverrides(tab, stage, *baseline), door_id + "|-"),
          "revertir en la pestana una entidad borrada la recrea desde la base");
    stage.add<physics::CapsuleCollider>();
    check(ecs::applyInheritedOverride(tab, stage, root_id + "|+CapsuleCollider", variant_file, &error),
          "aplicar a la base un componente anadido en la pestana");
    ecs::World check1;
    ecs::Entity base_now = ecs::instantiatePrefab(check1, ecs::readPrefabFile(base_file));
    check(base_now.has<physics::CapsuleCollider>(), "la base lo tiene");
    // Borrar en la pestana y aplicar el borrado a la base.
    ecs::Entity tab_door = named(tab, stage, "Puerta").front();
    tab.destroy(tab_door);
    check(ecs::applyInheritedOverride(tab, stage, door_id + "|-", variant_file, &error), "aplicar a la base una entidad borrada en la pestana");
    ecs::World check2;
    check(named(check2, ecs::instantiatePrefab(check2, ecs::readPrefabFile(base_file)), "Puerta").empty(), "la base ya no la tiene");
}

void testRebaseAndNest(const std::filesystem::path& root) {
    std::printf("Cambiar la base de una variante y anidar\n");
    std::string error;
    const std::filesystem::path pf = root / "Prefabs" / "Bases";
    std::filesystem::create_directories(pf);
    const std::filesystem::path a_file = pf / "Lampara.crprefab";
    const std::filesystem::path mid_file = pf / "LamparaAzul.crprefab";
    const std::filesystem::path v_file = pf / "LamparaGrande.crprefab";
    const std::filesystem::path other_file = pf / "Farol.crprefab";
    {
        ecs::World w;
        ecs::Entity lamp = w.create("Lampara");
        lamp.add<ecs::Light>().intensity = 2.0f;
        w.create("Pantalla", lamp).add<physics::BoxCollider>();
        check(ecs::createPrefab(w, lamp, a_file, &error), "crear Lampara");
        ecs::Entity farol = w.create("Farol");
        farol.add<ecs::Light>().intensity = 9.0f;
        check(ecs::createPrefab(w, farol, other_file, &error), "crear Farol (otro prefab)");
    }
    check(ecs::createPrefabVariant(a_file, mid_file, &error) && ecs::createPrefabVariant(a_file, v_file, &error), "dos variantes de Lampara");
    locate({a_file, mid_file, v_file, other_file});
    ecs::World w;
    {
        ecs::Entity mid = ecs::instantiatePrefab(w, ecs::readPrefabFile(mid_file));
        mid.get<ecs::Light>().color = Vec3{0.0f, 0.0f, 1.0f};
        check(!ecs::applyInstance(w, mid, mid_file, &error).empty(), "LamparaAzul: color azul");
        ecs::Entity big = ecs::instantiatePrefab(w, ecs::readPrefabFile(v_file));
        big.get<ecs::Light>().range = 40.0f;
        check(!ecs::applyInstance(w, big, v_file, &error).empty(), "LamparaGrande: alcance 40");
    }
    ecs::World scene;
    ecs::Entity placed = ecs::instantiatePrefab(scene, ecs::readPrefabFile(v_file));
    placed.get<ecs::Light>().intensity = 6.0f;  // cambio propio de la instancia
    ecs::recordOverrides(scene, placed, ecs::readPrefabFile(v_file));
    const auto shape = [](ecs::World& world, ecs::Entity e) {
        e.get<ecs::PrefabInstance>().revision = 0;
        e.get<ecs::PrefabInstance>().overrides.clear();
        return normalized(world, e);
    };
    ecs::World before_world;
    const std::string before = shape(before_world, ecs::instantiatePrefab(before_world, ecs::readPrefabFile(v_file)));

    check(ecs::setPrefabVariantBase(v_file, mid_file, &error) &&
              ecs::prefabVariantBase(ecs::readPrefabFileRaw(v_file)) == ecs::prefabUuid(ecs::readPrefabFileRaw(mid_file)),
          "LamparaGrande pasa a ser variante de LamparaAzul");
    ecs::World after_world;
    ecs::Entity after = ecs::instantiatePrefab(after_world, ecs::readPrefabFile(v_file));
    check(shape(after_world, after) == before && after.get<ecs::Light>().range == 40.0f && after.get<ecs::Light>().color.z < 0.9f &&
              after.get<ecs::Light>().color.x == 1.0f,
          "da lo mismo que antes: su alcance y el color de antes (no el azul de la nueva base)");
    check(ecs::readPrefabFileRaw(v_file).find("\"color\"") != std::string::npos, "el color de antes queda como diferencia");
    {
        ecs::Entity mid = ecs::instantiatePrefab(w, ecs::readPrefabFile(mid_file));
        mid.get<ecs::Light>().intensity = 12.0f;
        check(!ecs::applyInstance(w, mid, mid_file, &error).empty(), "cambiar la nueva base");
    }
    ecs::World after2;
    check(ecs::instantiatePrefab(after2, ecs::readPrefabFile(v_file)).get<ecs::Light>().intensity == 12.0f,
          "lo que cambia la nueva base le llega a la variante");
    error.clear();
    const std::string mid_before = ecs::readPrefabFileRaw(mid_file);
    check(!ecs::setPrefabVariantBase(mid_file, v_file, &error) && error.find("ciclo") != std::string::npos &&
              ecs::readPrefabFileRaw(mid_file) == mid_before,
          "cambiar la base a una variante propia se rechaza (ciclo) sin tocar el archivo");
    check(!ecs::setPrefabVariantBase(a_file, mid_file, &error), "un prefab que no es variante no cambia de base");

    // A un prefab sin relacion: la raiz cambia de id y la instancia de la escena la sigue.
    check(ecs::setPrefabVariantBase(v_file, other_file, &error), "LamparaGrande pasa a ser variante de Farol");
    ecs::World after3;
    ecs::Entity moved = ecs::instantiatePrefab(after3, ecs::readPrefabFile(v_file));
    check(moved.get<ecs::Light>().range == 40.0f && moved.get<ecs::Light>().intensity == 12.0f &&
              named(after3, moved, "Pantalla").size() == 1 && moved.childCount() == 1,
          "con otra base da lo mismo que antes (la Pantalla queda como propia)");
    const std::string v_text = ecs::readPrefabFile(v_file);
    const int synced = ecs::syncOutdatedInstances(scene, [&](const Uuid& id) { return id == ecs::prefabUuid(v_text) ? v_text : std::string{}; });
    const std::string new_root = moved.get<ecs::PrefabLink>().source;
    check(synced == 1 && placed.get<ecs::PrefabLink>().source == new_root && placed.has<ecs::Light>() &&
              placed.get<ecs::Light>().range == 40.0f && named(scene, placed, "Pantalla").size() == 1 && placed.childCount() == 1,
          "la instancia de la escena se pone al dia: su raiz toma el id nuevo y no se duplica nada");

    // Anidar desde fuera (herramientas MCP): Farol dentro de Lampara.
    const std::string nested = ecs::addNestedPrefab(a_file, other_file, {}, &error);
    ecs::World nw;
    ecs::Entity with = ecs::instantiatePrefab(nw, ecs::readPrefabFile(a_file));
    check(!nested.empty() && named(nw, with, "Farol").size() == 1 && ecs::prefabDependencies(a_file).size() == 1,
          "addNestedPrefab: Lampara gana un Farol enlazado");
    const auto origin = ecs::prefabEntityOrigin(a_file, nested);
    check(origin && origin->nested == nested && std::filesystem::equivalent(origin->file, other_file), "el Farol sale como anidado");
    error.clear();
    const std::string farol_before = ecs::readPrefabFileRaw(other_file);
    check(ecs::addNestedPrefab(other_file, a_file, {}, &error).empty() && error.find("ciclo") != std::string::npos &&
              ecs::readPrefabFileRaw(other_file) == farol_before,
          "anidar Lampara dentro de Farol (que ya esta dentro de ella) se rechaza");
    check(ecs::addNestedPrefab(a_file, other_file, "no-existe", &error).empty(), "anidar bajo una entidad que no esta se rechaza");
}

void testDependencyStamps(const std::filesystem::path& root) {
    std::printf("Caches: hijo editado fuera del motor\n");
    const std::filesystem::path pf = root / "Prefabs" / "Bases";
    const std::filesystem::path a_file = pf / "Lampara.crprefab";
    const std::filesystem::path other_file = pf / "Farol.crprefab";
    std::vector<std::filesystem::path> deps;
    const std::string text = ecs::readPrefabFile(a_file, &deps);
    check(!text.empty() && deps.size() == 1 && std::filesystem::equivalent(deps[0], other_file),
          "readPrefabFile con dependencias: el archivo del Farol anidado");
    std::vector<std::filesystem::path> none;
    check(!ecs::readPrefabFile(root / "Prefabs" / "Farola.crprefab", &none).empty() && none.empty(),
          "un prefab de siempre no tiene dependencias");
    const std::uint64_t stamp = ecs::prefabFilesStamp(deps);
    check(stamp == ecs::prefabFilesStamp(deps), "el sello es estable");
    // Fuera del motor: otro texto y otra fecha (sin pasar por writeText).
    std::string raw = ecs::readPrefabFileRaw(other_file);
    const std::size_t at = raw.find("9.0");
    if (at != std::string::npos) raw.replace(at, 3, "5.0");
    const std::uint64_t writes = ecs::prefabWriteGeneration();
    {
        std::ofstream out(other_file, std::ios::binary | std::ios::trunc);
        out << raw;
    }
    std::error_code ec;
    std::filesystem::last_write_time(other_file, std::filesystem::last_write_time(other_file, ec) + std::chrono::seconds(5), ec);
    check(ecs::prefabWriteGeneration() == writes && ecs::prefabFilesStamp(deps) != stamp,
          "el sello cambia aunque el motor no se entere (sin prefabWriteGeneration)");
}

std::string linkOf(ecs::World& w, ecs::Entity root, const std::string& name) {
    const std::vector<ecs::Entity> found = named(w, root, name);
    return found.empty() ? std::string{} : found.front().get<ecs::PrefabLink>().source;
}

void testNestedRootsAndRows(const std::filesystem::path& root) {
    std::printf("Anidados: raices, filas del Inspector y borrar la parte entera\n");
    std::string error;
    const std::filesystem::path pf = root / "Prefabs" / "Partes";
    std::filesystem::create_directories(pf);
    const std::filesystem::path wheel_file = pf / "Rodillo.crprefab";
    const std::filesystem::path cart_file = pf / "Carro.crprefab";
    const std::filesystem::path red_file = pf / "CarroRojo.crprefab";
    const std::filesystem::path train_file = pf / "Tren.crprefab";
    cvar::Registry::instance().set("prefab.SaveNested", "true", &error, true);
    {
        ecs::World w;
        ecs::Entity wheel = w.create("Rodillo");
        wheel.add<physics::BoxCollider>();
        w.create("Eje", wheel).add<ecs::Light>().intensity = 3.0f;
        check(ecs::createPrefab(w, wheel, wheel_file, &error), "crear Rodillo (Rodillo > Eje)");
        locate({wheel_file});
        ecs::Entity cart = w.create("Carro");
        cart.add<ecs::Light>();
        ecs::Entity chassis = w.create("Chasis", cart);
        chassis.add<physics::BoxCollider>();
        ecs::Entity placed = ecs::instantiatePrefab(w, wheel_file, chassis);
        placed.setLocalPosition(Vec3{1.0f, 2.0f, 3.0f});
        check(ecs::createPrefab(w, cart, cart_file, &error), "crear Carro (Carro > Chasis > Rodillo anidado)");
        check(ecs::createPrefab(w, w.create("Tren"), train_file, &error), "crear Tren");
    }
    cvar::Registry::instance().set("prefab.SaveNested", "false", &error, true);
    check(ecs::createPrefabVariant(cart_file, red_file, &error), "variante CarroRojo");
    locate({wheel_file, cart_file, red_file});
    const std::string in_train = ecs::addNestedPrefab(train_file, cart_file, {}, &error);
    check(!in_train.empty(), "anidar el Carro en el Tren");
    locate({wheel_file, cart_file, red_file, train_file});

    ecs::World ids;
    ecs::Entity cart_ids = ecs::instantiatePrefab(ids, ecs::readPrefabFile(cart_file));
    ecs::Entity red_ids = ecs::instantiatePrefab(ids, ecs::readPrefabFile(red_file));
    ecs::Entity train_ids = ecs::instantiatePrefab(ids, ecs::readPrefabFile(train_file));
    const std::string cart_root = cart_ids.get<ecs::PrefabLink>().source;
    const std::string chassis = linkOf(ids, cart_ids, "Chasis");
    const std::string wheel = linkOf(ids, cart_ids, "Rodillo");
    const std::string axle = linkOf(ids, cart_ids, "Eje");
    check(!chassis.empty() && !wheel.empty() && !axle.empty() && jsonCount(ecs::readPrefabFileRaw(cart_file), "\"nestedPrefab\"") == 1,
          "el Carro guarda el Rodillo como enlace");

    // Raices de las partes anidadas (icono de la Jerarquia), tambien las que
    // vienen de la base o de dentro de otro anidado.
    check(ecs::prefabNestedRoots(wheel_file).empty(), "un prefab de siempre no tiene raices anidadas");
    const auto cart_roots = ecs::prefabNestedRoots(cart_file);
    check(cart_roots.size() == 1 && cart_roots.count(wheel) == 1 && cart_roots.at(wheel).nested == wheel &&
              std::filesystem::equivalent(cart_roots.at(wheel).file, wheel_file),
          "Carro: la raiz del Rodillo, con su archivo");
    const auto red_roots = ecs::prefabNestedRoots(red_file);
    const std::string red_wheel = linkOf(ids, red_ids, "Rodillo");
    check(red_roots.size() == 1 && red_roots.count(red_wheel) == 1 && std::filesystem::equivalent(red_roots.at(red_wheel).file, wheel_file),
          "CarroRojo: la del Rodillo que le da su base");
    const auto train_roots = ecs::prefabNestedRoots(train_file);
    const std::string train_cart = linkOf(ids, train_ids, "Carro");
    const std::string train_wheel = linkOf(ids, train_ids, "Rodillo");
    check(train_roots.size() == 2 && train_roots.count(train_cart) == 1 && train_roots.count(train_wheel) == 1 &&
              std::filesystem::equivalent(train_roots.at(train_cart).file, cart_file) &&
              std::filesystem::equivalent(train_roots.at(train_wheel).file, wheel_file) && train_roots.at(train_wheel).nested == train_wheel,
          "Tren: la del Carro y la del Rodillo que va dentro del Carro");

    // Linea base de la pestana: la raiz anidada cuelga de su padre de aqui.
    const auto baseline = ecs::parsePrefabBaseline(cart_file);
    check(baseline != nullptr && ecs::prefabRecordParent(*baseline, wheel) == chassis && ecs::prefabRecordName(*baseline, wheel) == "Rodillo" &&
              ecs::prefabRecordParent(*baseline, axle) == wheel,
          "linea base del Carro: el Rodillo cuelga del Chasis y el Eje del Rodillo");
    const auto train_baseline = ecs::parsePrefabBaseline(train_file);
    check(train_baseline != nullptr && ecs::prefabRecordParent(*train_baseline, train_cart) == train_ids.get<ecs::PrefabLink>().source &&
              ecs::prefabRecordParent(*train_baseline, train_wheel) == linkOf(ids, train_ids, "Chasis"),
          "linea base del Tren: el Carro bajo la raiz y su Rodillo bajo su Chasis");
    if (baseline == nullptr) return;

    // Filas de estructura del Inspector (componentes quitados e hijos borrados).
    const std::vector<std::string> keys = {chassis + "|-BoxCollider", wheel + "|-", axle + "|-", cart_root + "|-Light",
                                           chassis + "|Transform|position", chassis + "|+Light"};
    const auto rows = ecs::prefabStructureOverrides(keys, baseline.get(), chassis);
    check(rows.size() == 2 && rows[0].key == chassis + "|-BoxCollider" && rows[0].name == "BoxCollider" &&
              rows[0].kind == ecs::PrefabOverrideKey::Kind::RemovedComponent && rows[1].key == wheel + "|-" && rows[1].name == "Rodillo" &&
              rows[1].kind == ecs::PrefabOverrideKey::Kind::RemovedEntity,
          "Chasis: su componente quitado y el Rodillo borrado (no el Eje, que colgaba del Rodillo)");
    const auto root_rows = ecs::prefabStructureOverrides(keys, baseline.get(), cart_root);
    check(root_rows.size() == 1 && root_rows[0].name == "Light", "raiz: solo su Light quitada");
    check(ecs::prefabStructureOverrides(keys, nullptr, chassis).size() == 1 && ecs::prefabStructureOverrides(keys, baseline.get(), "").empty(),
          "sin documento solo salen los componentes; sin entidad, nada");

    // Pestana del Carro: borrar el Rodillo entero (sin guardar).
    const std::string wheel_raw = ecs::readPrefabFileRaw(wheel_file);
    ecs::World tab;
    ecs::Entity stage = ecs::instantiatePrefab(tab, ecs::readPrefabFile(cart_file));
    tab.destroy(named(tab, stage, "Rodillo").front());
    const auto live = ecs::prefabStageOverrides(tab, stage, *baseline);
    const auto live_rows = ecs::prefabStructureOverrides(live, baseline.get(), chassis);
    check(hasKey(live, wheel + "|-") && hasKey(live, axle + "|-") && live_rows.size() == 1 && live_rows[0].name == "Rodillo",
          "en vivo: el Rodillo borrado sale como hijo borrado del Chasis");
    error.clear();
    check(!ecs::applyInheritedOverride(tab, stage, wheel + "|-", cart_file, &error) && !error.empty() &&
              ecs::readPrefabFileRaw(wheel_file) == wheel_raw,
          "aplicar a la base el borrado de la raiz anidada se rechaza (el Rodillo no se toca)");
    check(ecs::revertInheritedOverride(tab, stage, wheel + "|-", cart_file), "revertir en la pestana la raiz anidada borrada");
    const std::vector<ecs::Entity> back = named(tab, stage, "Rodillo");
    check(back.size() == 1 && back[0].parent() == named(tab, stage, "Chasis").front() && named(tab, back[0], "Eje").size() == 1 &&
              back[0].localPosition().x == 1.0f && back[0].localPosition().z == 3.0f &&
              !hasKey(ecs::prefabStageOverrides(tab, stage, *baseline), wheel + "|-"),
          "vuelve bajo el Chasis, en su sitio del Carro y con su Eje");

    // Aplicar a la base un componente con referencias: las de fuera del
    // Rodillo (el Chasis del Carro) no se llevan alli.
    ecs::Entity tab_wheel = back.empty() ? stage : back[0];
    tab_wheel.add<ecs::PhysBones>().colliders = {named(tab, stage, "Chasis").front().uuid(), named(tab, stage, "Eje").front().uuid()};
    check(ecs::applyInheritedOverride(tab, stage, wheel + "|+PhysBones", cart_file, &error), "aplicar al Rodillo un componente anadido");
    const std::string wheel_now = ecs::readPrefabFileRaw(wheel_file);
    ecs::World alone;
    ecs::Entity solo = ecs::instantiatePrefab(alone, ecs::readPrefabFile(wheel_file));
    int valid = 0;
    bool to_axle = false;
    for (const Uuid& id : solo.has<ecs::PhysBones>() ? solo.get<ecs::PhysBones>().colliders : std::vector<Uuid>{}) {
        if (!id.valid()) continue;
        ++valid;
        to_axle = id == named(alone, solo, "Eje").front().uuid();
    }
    check(solo.has<ecs::PhysBones>() && valid == 1 && to_axle && wheel_now.find(chassis) == std::string::npos,
          "el Rodillo guarda la referencia a su Eje; la del Chasis queda vacia alli");
    const auto after_apply = ecs::prefabStageOverrides(tab, stage, *ecs::parsePrefabBaseline(cart_file));
    check(!hasKey(after_apply, wheel + "|+PhysBones") && hasKey(after_apply, wheel + "|PhysBones|colliders"),
          "en la pestana queda la referencia al Chasis como diferencia del Carro");

    // Tren: el Rodillo que esta dentro del Carro anidado se borra del Carro.
    ecs::World train_tab;
    ecs::Entity train_stage = ecs::instantiatePrefab(train_tab, ecs::readPrefabFile(train_file));
    train_tab.destroy(named(train_tab, train_stage, "Rodillo").front());
    check(ecs::applyInheritedOverride(train_tab, train_stage, train_wheel + "|-", train_file, &error) &&
              jsonCount(ecs::readPrefabFileRaw(cart_file), "\"nestedPrefab\"") == 0 && ecs::readPrefabFileRaw(wheel_file) == wheel_now,
          "desde el Tren, aplicar a la base borra el Rodillo del Carro (el Rodillo no cambia)");

    // Instancia en una escena: Aplicar quita la parte anidada del prefab.
    const std::string again = ecs::addNestedPrefab(cart_file, wheel_file, chassis, &error);
    check(!again.empty(), "volver a anidar el Rodillo en el Carro");
    const std::string cart_text = ecs::readPrefabFile(cart_file);
    ecs::World scene;
    ecs::Entity inst = ecs::instantiatePrefab(scene, cart_text);
    scene.destroy(named(scene, inst, "Rodillo").front());
    ecs::recordOverrides(scene, inst, cart_text);
    const std::vector<std::string> inst_keys = inst.get<ecs::PrefabInstance>().overrides;
    const auto inst_rows = ecs::prefabStructureOverrides(inst_keys, ecs::parsePrefabText(cart_text).get(), chassis);
    check(hasKey(inst_keys, again + "|-") && inst_rows.size() == 1 && inst_rows[0].name == "Rodillo",
          "instancia: el Rodillo borrado sale en el Chasis");
    error.clear();
    check(ecs::applyOverride(scene, inst, again + "|-", cart_file, /*to_base=*/true, &error).empty() && !error.empty() &&
              ecs::readPrefabFileRaw(wheel_file) == wheel_now,
          "instancia: aplicar a la base (el Rodillo) el borrado de su raiz se rechaza");
    const std::string applied = ecs::applyOverride(scene, inst, again + "|-", cart_file, false, &error);
    ecs::World check1;
    ecs::Entity fresh = ecs::instantiatePrefab(check1, applied);
    check(!applied.empty() && named(check1, fresh, "Rodillo").empty() && named(check1, fresh, "Eje").empty() &&
              jsonCount(ecs::readPrefabFileRaw(cart_file), "\"nestedPrefab\"") == 0 && inst.get<ecs::PrefabInstance>().overrides.empty(),
          "Aplicar lo quita del Carro (enlace y entidades) y la instancia queda al dia");
}

}  // namespace

int main() {
    physics::registerPhysicsComponents();
    ecs::registerPrefabComponents();
    scripting::registerScriptComponents();
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_prefab_tests";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    const std::filesystem::path file = root / "Prefabs" / "Farola.crprefab";

    std::printf("Crear e instanciar\n");
    ecs::World world;
    ecs::Entity lamp = world.create("Farola");
    lamp.setWorldPosition(Vec3{10.0f, 0.0f, 5.0f});
    lamp.add<physics::BoxCollider>().size = Vec3{0.3f, 3.0f, 0.3f};
    ecs::Entity bulb = world.create("Bombilla", lamp);
    bulb.setLocalPosition(Vec3{0.0f, 3.0f, 0.0f});
    ecs::Light& light = bulb.add<ecs::Light>();
    light.type = ecs::LightType::Point;
    light.intensity = 10.0f;
    light.color = Vec3{1.0f, 0.8f, 0.5f};
    std::string error;
    check(ecs::createPrefab(world, lamp, file, &error) && std::filesystem::exists(file), "crear el prefab desde una entidad");
    const std::string v1 = ecs::readPrefabFile(file);
    check(ecs::prefabRevision(v1) == 1 && ecs::prefabName(v1) == "Farola" && ecs::prefabUuid(v1).valid() &&
              lamp.has<ecs::PrefabInstance>() && bulb.has<ecs::PrefabLink>() &&
              lamp.get<ecs::PrefabInstance>().prefab.uuid == ecs::prefabUuid(v1),
          "el archivo tiene revision, nombre y UUID; la entidad pasa a ser su instancia");
    check(v1.find("PrefabLink") == std::string::npos && v1.find("\"position\": [\n") != std::string::npos,
          "el archivo no guarda los enlaces");
    ecs::Entity a = ecs::instantiatePrefab(world, file);
    ecs::Entity b = ecs::instantiatePrefab(world, file);
    a.setWorldPosition(Vec3{0.0f, 0.0f, 0.0f});
    b.setWorldPosition(Vec3{20.0f, 0.0f, 0.0f});
    check(a.valid() && b.valid() && a.uuid() != b.uuid() && child(a, "Bombilla").valid() &&
              child(a, "Bombilla").get<ecs::Light>().intensity == 10.0f && a.has<physics::BoxCollider>(),
          "instanciar dos copias con sus hijos y componentes");
    check(ecs::prefabInstances(world, ecs::prefabUuid(v1)).size() == 3 && ecs::prefabRoot(child(a, "Bombilla")) == a,
          "prefabInstances y prefabRoot");
    ecs::recordOverrides(world, a, v1);
    ecs::recordOverrides(world, lamp, v1);
    check(a.get<ecs::PrefabInstance>().overrides.empty() && lamp.get<ecs::PrefabInstance>().overrides.empty(),
          "una instancia recien creada no tiene cambios propios (ni por su posicion)");

    std::printf("Cambios propios y aplicar\n");
    // A: su propia intensidad y un componente mas.
    child(a, "Bombilla").get<ecs::Light>().intensity = 25.0f;
    a.add<physics::SphereCollider>();
    ecs::recordOverrides(world, a, v1);
    const auto& ov = a.get<ecs::PrefabInstance>().overrides;
    check(ov.size() == 2, "se apuntan los cambios propios de una instancia");
    // B se cambia y se aplica al prefab: color nuevo y un hijo nuevo.
    child(b, "Bombilla").get<ecs::Light>().color = Vec3{0.2f, 0.6f, 1.0f};
    child(b, "Bombilla").get<ecs::Light>().intensity = 12.0f;
    ecs::Entity sign = world.create("Cartel", b);
    sign.add<physics::BoxCollider>();
    const std::string v2 = ecs::applyInstance(world, b, file, &error);
    check(!v2.empty() && ecs::prefabRevision(v2) == 2 && sign.has<ecs::PrefabLink>() && b.get<ecs::PrefabInstance>().overrides.empty(),
          "aplicar una instancia crea la revision 2 (con el hijo nuevo)");
    {
        const nlohmann::json j = nlohmann::json::parse(v2, nullptr, false);
        const nlohmann::json& pos = j["entities"][0]["components"]["Transform"]["position"];
        check(b.worldPosition().x == 20.0f && pos.is_array() && pos[0].get<float>() == 0.0f,
              "la posicion de la instancia no pasa al prefab");
    }
    ecs::syncInstance(world, a, v2);
    ecs::syncInstance(world, lamp, v2);
    const ecs::Light& la = child(a, "Bombilla").get<ecs::Light>();
    check(std::abs(la.color.z - 1.0f) < 1e-5f && la.intensity == 25.0f,
          "la otra instancia recibe el color nuevo y conserva su intensidad propia");
    check(child(a, "Cartel").valid() && child(a, "Cartel").has<physics::BoxCollider>() && child(lamp, "Cartel").valid(),
          "y el hijo nuevo del prefab aparece en todas");
    check(a.has<physics::SphereCollider>() && a.worldPosition().x == 0.0f && a.get<ecs::PrefabInstance>().revision == 2,
          "conserva su componente anadido y su posicion; queda en la revision 2");
    check(std::abs(child(lamp, "Bombilla").get<ecs::Light>().intensity - 12.0f) < 1e-5f, "una instancia sin cambios lo recibe todo");

    std::printf("Borrar, revertir y desempaquetar\n");
    // A borra el cartel: al actualizar no vuelve.
    world.destroy(child(a, "Cartel"));
    ecs::recordOverrides(world, a, v2);
    ecs::syncInstance(world, a, v2);
    check(!child(a, "Cartel").valid(), "un hijo borrado en la instancia no vuelve al actualizar");
    // Revertir: todo como el prefab.
    ecs::revertInstance(world, a, v2);
    check(child(a, "Cartel").valid() && std::abs(child(a, "Bombilla").get<ecs::Light>().intensity - 12.0f) < 1e-5f &&
              !a.has<physics::SphereCollider>() && a.get<ecs::PrefabInstance>().overrides.empty() && a.worldPosition().x == 0.0f,
          "revertir: igual que el prefab (salvo su posicion)");
    // El prefab quita un hijo: desaparece de las instancias.
    world.destroy(child(b, "Cartel"));
    const std::string v3 = ecs::applyInstance(world, b, file, &error);
    ecs::syncInstance(world, a, v3);
    check(!child(a, "Cartel").valid() && ecs::prefabRevision(v3) == 3, "quitar un hijo del prefab lo quita de las instancias");
    ecs::unpackInstance(world, lamp);
    check(!lamp.has<ecs::PrefabInstance>() && !child(lamp, "Bombilla").has<ecs::PrefabLink>() &&
              ecs::prefabInstances(world, ecs::prefabUuid(v3)).size() == 2,
          "desempaquetar: entidades normales");

    std::printf("Escenas y la API de los scripts\n");
    child(a, "Bombilla").get<ecs::Light>().intensity = 40.0f;
    ecs::recordOverrides(world, a, v3);
    const std::string scene = ecs::serializeWorld(world);
    ecs::World loaded;
    check(ecs::deserializeWorld(loaded, scene), "guardar y cargar la escena");
    const auto instances = ecs::prefabInstances(loaded, ecs::prefabUuid(v3));
    ecs::Entity la2;
    for (ecs::Entity e : instances) {
        if (e.uuid() == a.uuid()) la2 = e;
    }
    check(instances.size() == 2 && la2.valid() && la2.get<ecs::PrefabInstance>().overrides.size() == 1 &&
              child(la2, "Bombilla").get<ecs::PrefabLink>().source == child(a, "Bombilla").get<ecs::PrefabLink>().source,
          "la escena guarda las instancias, sus enlaces y sus cambios propios");
    // Una revision nueva con la escena cerrada: al abrirla se actualiza (y respeta el cambio propio).
    child(b, "Bombilla").get<ecs::Light>().range = 33.0f;
    const std::string v4 = ecs::applyInstance(world, b, file, &error);
    const int synced = ecs::syncOutdatedInstances(loaded, [&](const Uuid& id) { return id == ecs::prefabUuid(v4) ? v4 : std::string{}; });
    check(synced == 2 && la2.get<ecs::PrefabInstance>().revision == 4 && child(la2, "Bombilla").get<ecs::Light>().range == 33.0f && child(la2, "Bombilla").get<ecs::Light>().intensity == 40.0f,
          "al abrir una escena con una revision vieja, se actualiza respetando lo propio");

    scripting::ScriptSystem scripts;
    scripts.setAssetsRoot(root);
    scripts.start(world);
    using scripting::api::Value;
    scripting::api::NativeApi& api = scripts.nativeApi();
    const Value f = api.call("Scene.instantiate", {Value("Prefabs/Farola"), Value(core::Vec3{1, 2, 3}), Value(core::Vec3{0, 90, 0})});
    const Value g = api.call("Scene.instantiate", {Value("Prefabs/Farola.crprefab")});
    const Value nada = api.call("Scene.instantiate", {Value("Prefabs/NoExiste")});
    const ecs::Entity farola = world.wrap(f.asEntity());
    const bool found = farola.valid() && api.call("Entity:find", {Value("Bombilla")}, f).asEntity() != entt::entity{entt::null};
    std::printf("  (%s %.1f)\n", farola.valid() ? farola.name().c_str() : "-", farola.valid() ? farola.worldPosition().y : 0.0f);
    check(farola.valid() && farola.name() == "Farola" && std::abs(farola.worldPosition().y - 2.0f) < 1e-4f && found &&
              world.wrap(g.asEntity()).valid() && nada.asEntity() == entt::entity{entt::null} &&
              ecs::prefabInstances(world, ecs::prefabUuid(v4)).size() == 4,
          "Scene.instantiate(\"Prefabs/Farola\", posicion, giro) desde la API");
    scripts.stop();

    testNested(root);
    testVariants(root);
    testCycles(root);
    testParity(root);
    testDataPack(root);
    testFlatUnchanged(root);
    testReview(root);
    testBlendShapeWeights(root);
    testStructuralOverrides(root);
    testStructuralToBaseClearsVariant(root);
    testStageLive(root);
    testRebaseAndNest(root);
    testDependencyStamps(root);
    testNestedRootsAndRows(root);

    std::filesystem::remove_all(root, ec);
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
