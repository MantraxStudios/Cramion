// Prefabs en el editor (como Unity): crear un prefab arrastrando un objeto
// al Proyecto (o con el menu de la Jerarquia), ponerlo en la escena
// arrastrando el .crprefab, y en el Inspector la barra de la instancia con
// Aplicar / Revertir / Desempaquetar. Los cambios propios de cada instancia
// se apuntan solos antes de cada paso de deshacer, y las instancias que se
// quedaron en una revision vieja se ponen al dia al abrir la escena o cuando
// el .crprefab cambia en disco.

#include "EditorApp.h"

#include "Dialogs.h"

#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <unordered_set>

namespace cramion::editor {

namespace {

constexpr ImU32 kPrefabBlue = IM_COL32(95, 170, 255, 255);

// Nombre de archivo valido en Windows a partir del nombre del objeto.
std::string fileSafe(std::string name) {
    for (char& c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' ||
            c == '*' || static_cast<unsigned char>(c) < 32) {
            c = '_';
        }
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
    return name.empty() ? std::string("Prefab") : name;
}

// La entidad de la instancia enlazada a `source` (para mostrar sus cambios).
ecs::Entity linkedEntity(ecs::World& world, ecs::Entity root, const std::string& source) {
    ecs::Entity found;
    std::vector<ecs::Entity> stack{root};
    while (!stack.empty() && !found.valid()) {
        const ecs::Entity e = stack.back();
        stack.pop_back();
        if (e != root && e.has<ecs::PrefabInstance>()) continue;
        if (const ecs::PrefabLink* link = e.tryGet<ecs::PrefabLink>(); link != nullptr && link->source == source) found = e;
        for (const entt::entity child : e.children()) stack.push_back(world.wrap(child));
    }
    return found;
}

// "entidad|Componente|campo" -> "Bombilla > Light.intensity" (para leerlo).
std::string describeOverride(ecs::World& world, ecs::Entity root, const std::string& key) {
    const std::size_t bar = key.find('|');
    if (bar == std::string::npos) return key;
    const ecs::Entity e = linkedEntity(world, root, key.substr(0, bar));
    const std::string who = e.valid() ? e.name() : std::string("(borrado)");
    std::string what = key.substr(bar + 1);
    if (what == "-") return who + ": borrado en la instancia";
    if (!what.empty() && what[0] == '#') return who + ": " + what.substr(1);
    if (!what.empty() && what[0] == '+') return who + ": componente anadido " + what.substr(1);
    if (!what.empty() && what[0] == '-') return who + ": componente quitado " + what.substr(1);
    if (const std::size_t field = what.find('|'); field != std::string::npos) what[field] = '.';
    return who + " > " + what;
}

}  // namespace

const std::string& EditorApp::prefabText(const Uuid& uuid) {
    static const std::string kEmpty;
    if (prefab_texts_version_ != database_version_) {
        forgetPrefabTexts();
        prefab_texts_version_ = database_version_;
        // Donde esta cada prefab (los enlaces de anidados y variantes que no
        // estan en su ruta relativa se buscan por UUID, tambien desde los
        // hilos de IO).
        if (database_) {
            std::vector<std::pair<Uuid, std::filesystem::path>> locations;
            for (const assets::AssetInfo& info : database_->all()) {
                if (info.type != assets::AssetType::Prefab || info.path.empty()) continue;
                locations.emplace_back(info.uuid, info.path.is_absolute() ? info.path : database_->root() / info.path);
            }
            ecs::setPrefabLocations(std::move(locations));
        }
    }
    const std::string key = uuid.toString();
    if (const auto it = prefab_texts_.find(key); it != prefab_texts_.end()) return it->second;
    const std::filesystem::path path = prefabPath(uuid);
    if (path.empty()) return kEmpty;
    return prefab_texts_.emplace(key, ecs::readPrefabFile(path)).first->second;
}

std::filesystem::path EditorApp::prefabPath(const Uuid& uuid) const {
    if (!database_ || !uuid.valid()) return {};
    const auto info = database_->find(uuid);
    return info && info->type == assets::AssetType::Prefab ? info->path : std::filesystem::path{};
}

void EditorApp::createPrefabsFromSelection(const std::filesystem::path& target_folder) {
    createPrefabs(topLevelSelection(), target_folder);
}

void EditorApp::createPrefabs(const std::vector<ecs::Entity>& entities, const std::filesystem::path& target_folder) {
    if (!has_project_) return;
    if (playing()) {
        std::cerr << "[Prefab] Sal del modo Play para crear prefabs\n";
        return;
    }
    const std::filesystem::path folder = target_folder.empty() ? project_.assetsFolder() / "Prefabs" : target_folder;
    int created = 0;
    for (ecs::Entity e : entities) {
        const std::string name = fileSafe(e.name());
        std::filesystem::path path = folder / dialogs::fromUtf8(name + ecs::kPrefabExtension);
        for (int i = 2; std::filesystem::exists(path); ++i) {
            path = folder / dialogs::fromUtf8(name + " " + std::to_string(i) + ecs::kPrefabExtension);
        }
        std::string error;
        if (ecs::createPrefab(world_, e, path, &error)) {
            ++created;
            std::cout << "[Prefab] Creado " << dialogs::utf8(path.filename()) << " (el objeto es ahora su instancia)\n";
        } else {
            std::cerr << "[Prefab] No se pudo crear " << dialogs::utf8(path.filename()) << ": " << error << "\n";
        }
    }
    if (created > 0) {
        refreshDatabase();
        commit();
    }
}

ecs::Entity EditorApp::instantiatePrefabAsset(const Uuid& uuid, ecs::Entity parent,
                                              const std::optional<core::Vec3>& world_position) {
    if (!parent.valid()) parent = prefabStageRoot();
    const std::string text = prefabText(uuid);
    if (text.empty()) {
        std::cerr << "[Prefab] No se pudo leer el prefab\n";
        return {};
    }
    ecs::Entity root = ecs::instantiatePrefab(world_, text, parent);
    if (!root.valid()) {
        std::cerr << "[Prefab] El prefab esta vacio o danado\n";
        return {};
    }
    if (world_position) {
        root.setWorldPosition(*world_position);
    } else if (!parent.valid()) {
        // Sin sitio: delante de la camara del editor, como Unity.
        const scene::Camera& camera = scene_.camera();
        root.setWorldPosition(camera.position() + camera.forward() * 6.0f);
    }
    selectOnly(root.uuid());
    revealInHierarchy(root.uuid());
    commit();
    return root;
}

void EditorApp::applyPrefab(ecs::Entity root) {
    if (!root.valid() || !root.has<ecs::PrefabInstance>()) return;
    if (playing()) {
        std::cerr << "[Prefab] Sal del modo Play para aplicar cambios al prefab\n";
        return;
    }
    const Uuid uuid = root.get<ecs::PrefabInstance>().prefab.uuid;
    const std::filesystem::path path = prefabPath(uuid);
    if (path.empty()) {
        std::cerr << "[Prefab] El asset del prefab ya no existe (desempaqueta la instancia o crea uno nuevo)\n";
        return;
    }
    std::string error;
    const std::string text = ecs::applyInstance(world_, root, path, &error);
    if (text.empty()) {
        std::cerr << "[Prefab] No se pudo guardar " << dialogs::utf8(path.filename()) << ": " << error << "\n";
        return;
    }
    forgetPrefabTexts();  // los que lo usan (anidado o variante) tambien cambian
    prefab_texts_[uuid.toString()] = text;
    // Las demas instancias de la escena reciben la version nueva ya.
    const int updated = ecs::syncOutdatedInstances(world_, [&](const Uuid& id) { return prefabText(id); });
    std::cout << "[Prefab] " << dialogs::utf8(path.filename()) << " aplicado (revision " << ecs::prefabRevision(text)
              << "), " << updated << " instancia(s) actualizada(s)\n";
    commit();
}

void EditorApp::revertPrefab(ecs::Entity root) {
    if (!root.valid() || !root.has<ecs::PrefabInstance>()) return;
    const std::string text = prefabText(root.get<ecs::PrefabInstance>().prefab.uuid);
    if (text.empty()) {
        std::cerr << "[Prefab] El asset del prefab ya no existe\n";
        return;
    }
    ecs::revertInstance(world_, root, text);
    commit();
}

void EditorApp::unpackPrefab(ecs::Entity root) {
    if (!root.valid() || !root.has<ecs::PrefabInstance>()) return;
    ecs::unpackInstance(world_, root);
    commit();
}

void EditorApp::selectPrefabInstances(const Uuid& prefab) {
    selection_.clear();
    for (const ecs::Entity e : ecs::prefabInstances(world_, prefab)) {
        selection_.push_back(e.uuid());
        active_ = e.uuid();
    }
    if (active_.valid()) revealInHierarchy(active_);
}

void EditorApp::syncPrefabInstances() {
    if (!has_project_ || !database_ || playing()) return;
    const int updated = ecs::syncOutdatedInstances(world_, [&](const Uuid& id) { return prefabText(id); });
    if (updated > 0) {
        std::cout << "[Prefab] " << updated << " instancia(s) puesta(s) al dia con su prefab\n";
        commit();
    }
}

std::shared_ptr<const ecs::ParsedPrefab> EditorApp::prefabDocument(const Uuid& uuid) {
    const std::filesystem::path path = prefabPath(uuid);
    if (path.empty()) return nullptr;
    const std::string& text = prefabText(uuid);
    if (text.empty()) return nullptr;
    std::error_code ec;
    const std::filesystem::file_time_type stamp = std::filesystem::last_write_time(path, ec);
    PrefabDocCache& cache = prefab_docs_[uuid];
    // Mismo archivo, misma fecha y mismo texto (Aplicar cambia los tres): el
    // documento ya parseado sirve. Antes se parseaba el .crprefab entero dos
    // veces por instancia (revision y cambios propios) en cada paso.
    if (cache.doc && !ec && cache.path == path && cache.stamp == stamp && cache.size == text.size()) return cache.doc;
    cache.path = path;
    cache.stamp = ec ? std::filesystem::file_time_type{} : stamp;
    cache.size = text.size();
    cache.doc = ecs::parsePrefabText(text);
    return cache.doc;
}

void EditorApp::recordPrefabOverrides(std::span<const ecs::Entity> changed, std::vector<ecs::Entity>& touched) {
    if (!database_ || changed.empty()) return;
    // Las instancias a las que pertenece lo que cambio, una vez cada una (las
    // demas no pueden tener cambios propios nuevos).
    std::unordered_set<entt::entity> seen;
    for (const ecs::Entity& e : changed) {
        const ecs::Entity root = ecs::prefabRoot(e);
        if (!root.valid() || !seen.insert(root.handle()).second) continue;
        const ecs::PrefabInstance& instance = root.get<ecs::PrefabInstance>();
        const std::shared_ptr<const ecs::ParsedPrefab> doc = prefabDocument(instance.prefab.uuid);
        // Solo con la misma revision: si no, todo lo nuevo pareceria propio.
        if (doc == nullptr || ecs::prefabRevision(*doc) != instance.revision) continue;
        ecs::recordOverrides(world_, root, *doc);
        touched.push_back(root);
    }
}

// Barra de la instancia arriba del Inspector (azul, como Unity).
void EditorApp::drawPrefabInspectorBar(ecs::Entity entity) {
    const ecs::Entity root = ecs::prefabRoot(entity);
    if (!root.valid()) return;
    // La raiz del escenario de un prefab: se edita el prefab mismo.
    if (root == prefabStageRoot()) {
        drawPrefabStageBanner();
        drawPrefabStructureOverrides(entity);  // componentes quitados e hijos borrados respecto a la base
        return;
    }
    const ecs::PrefabInstance& instance = root.get<ecs::PrefabInstance>();
    const Uuid prefab = instance.prefab.uuid;
    const std::filesystem::path path = prefabPath(prefab);
    const bool missing = path.empty();
    const std::string name = missing ? std::string("(prefab perdido)") : dialogs::utf8(path.stem());

    ImGui::PushID("prefab_bar");
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2);
    draw->ChannelsSetCurrent(1);
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    ImGui::Indent(6.0f);
    const ImU32 accent = missing ? IM_COL32(235, 90, 90, 255) : kPrefabBlue;
    imgui_.drawIcon(draw, Icon::ColliderBox, ImGui::GetCursorScreenPos(), ImGui::GetTextLineHeight(), accent);
    ImGui::Dummy(ImVec2(ImGui::GetTextLineHeight(), ImGui::GetTextLineHeight()));
    ImGui::SameLine();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(accent), "Prefab");
    ImGui::SameLine();
    ImGui::TextUnformatted(name.c_str());
    if (root != entity) {
        ImGui::SameLine();
        ImGui::TextDisabled("(parte de %s)", root.name().c_str());
    }
    if (!missing && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s\nRevision %d", dialogs::utf8(path).c_str(), instance.revision);
    }

    const std::size_t overrides = instance.overrides.size();
    if (ImGui::SmallButton("Seleccionar")) {
        if (!missing) current_folder_ = path.parent_path();
        selectOnly(root.uuid());
    }
    ImGui::SetItemTooltip("Selecciona la raiz de la instancia y muestra el asset en el Proyecto");
    ImGui::SameLine();
    ImGui::BeginDisabled(missing || playing());
    if (ImGui::SmallButton("Abrir")) openPrefabWorkspace(prefab);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Edita el prefab en su pestana (Jerarquia, vista y componentes);\nal guardar se actualizan todas sus instancias");
    ImGui::SameLine();
    ImGui::BeginDisabled(missing || playing());
    if (ImGui::SmallButton("Revertir")) revertPrefab(root);
    ImGui::SetItemTooltip("Olvida los cambios propios: queda igual que el prefab");
    ImGui::SameLine();
    if (ImGui::SmallButton("Aplicar")) applyPrefab(root);
    ImGui::SetItemTooltip("Guarda esta instancia como la nueva version del prefab\ny actualiza las demas instancias");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton("...")) ImGui::OpenPopup("prefab_more");
    if (ImGui::BeginPopup("prefab_more")) {
        if (ImGui::MenuItem("Seleccionar todas las instancias", nullptr, false, prefab.valid())) selectPrefabInstances(prefab);
        if (ImGui::MenuItem("Desempaquetar")) unpackPrefab(root);
        ImGui::SetItemTooltip("Quita el enlace: quedan objetos normales");
        ImGui::Separator();
        if (ImGui::MenuItem("Crear variante desde esta instancia", nullptr, false, !missing && !playing())) {
            createPrefabVariantFromInstance(root);
        }
        ImGui::SetItemTooltip("Un prefab nuevo basado en este con los cambios propios de la instancia;\n"
                              "la instancia pasa a la variante. Lo que no cambia se sigue heredando.");
        const Uuid base = missing ? Uuid{} : cachedPrefabVariantBase(prefab, path);
        if (ImGui::MenuItem("Abrir la base", nullptr, false, base.valid() && !prefabPath(base).empty() && !playing())) {
            openPrefabWorkspace(base);
        }
        if (ImGui::MenuItem("Desvincular de la base", nullptr, false, base.valid() && !playing())) {
            std::string error;
            if (ecs::detachPrefabVariant(path, &error)) {
                forgetPrefabTexts();
                syncPrefabInstances();
                std::cout << "[Prefab] " << name << " ya no es una variante (se quedo con lo que tenia)\n";
            } else {
                std::cerr << "[Prefab] No se pudo desvincular: " << error << "\n";
            }
        }
        ImGui::SetItemTooltip("La variante pasa a ser un prefab normal: los cambios de la base ya no le llegan");
        if (!missing) drawPrefabBaseMenu(prefab, path);
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (overrides == 0) {
        ImGui::TextDisabled("sin cambios propios");
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "%zu cambio(s) propio(s)", overrides);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::TextDisabled("Lo que esta instancia tiene distinto del prefab\n(se respeta al actualizarla):");
            std::size_t shown = 0;
            for (const std::string& key : instance.overrides) {
                if (++shown > 24) {
                    ImGui::TextDisabled("... y %zu mas", overrides - 24);
                    break;
                }
                ImGui::BulletText("%s", describeOverride(world_, root, key).c_str());
            }
            ImGui::EndTooltip();
        }
    }
    ImGui::Unindent(6.0f);
    ImGui::Dummy(ImVec2(0.0f, 2.0f));
    draw->ChannelsSetCurrent(0);
    const ImVec2 end(start.x + width, ImGui::GetCursorScreenPos().y);
    draw->AddRectFilled(start, end, (accent & 0x00FFFFFFu) | 0x22000000u, 4.0f);
    draw->AddRect(start, end, (accent & 0x00FFFFFFu) | 0x80000000u, 4.0f);
    draw->ChannelsMerge();
    ImGui::PopID();
    if (!missing) drawPrefabStructureOverrides(entity);
}

// Submenu "Prefab" del menu contextual de la Jerarquia.
void EditorApp::drawPrefabHierarchyMenu(ecs::Entity entity) {
    if (!ImGui::BeginMenu("Prefab")) return;
    const ecs::Entity root = ecs::prefabRoot(entity);
    const bool linked = root.valid();
    const bool missing = linked && prefabPath(root.get<ecs::PrefabInstance>().prefab.uuid).empty();
    if (ImGui::MenuItem("Crear prefab", nullptr, false, has_project_ && !playing())) createPrefabsFromSelection();
    ImGui::SetItemTooltip("Guarda el objeto (con sus hijos) en Assets/Prefabs.\nTambien: arrastrarlo al panel Proyecto.");
    ImGui::Separator();
    if (ImGui::MenuItem("Abrir prefab", nullptr, false, linked && !missing && !playing())) {
        openPrefabWorkspace(root.get<ecs::PrefabInstance>().prefab.uuid);
    }
    if (ImGui::MenuItem("Aplicar al prefab", nullptr, false, linked && !missing && !playing())) applyPrefab(root);
    if (ImGui::MenuItem("Revertir", nullptr, false, linked && !missing && !playing())) revertPrefab(root);
    if (ImGui::MenuItem("Desempaquetar", nullptr, false, linked)) unpackPrefab(root);
    // Anidados: abrir o desvincular el prefab del que viene esta entidad.
    {
        const ecs::PrefabLink* link = linked ? entity.tryGet<ecs::PrefabLink>() : nullptr;
        const std::filesystem::path path = linked && !missing ? prefabPath(root.get<ecs::PrefabInstance>().prefab.uuid) : std::filesystem::path{};
        // Copia: abrir o desvincular vacia la cache.
        const std::optional<ecs::PrefabOrigin> origin =
            link != nullptr && !path.empty() && !link->source.empty()
                ? cachedPrefabOrigin(root.get<ecs::PrefabInstance>().prefab.uuid, path, link->source)
                : std::nullopt;
        const bool nested = origin && !origin->nested.empty() && !origin->file.empty();
        if (ImGui::MenuItem("Abrir prefab anidado", nullptr, false, nested && !playing())) openPrefabWorkspace(origin->prefab);
        ImGui::SetItemTooltip("Edita el prefab que esta dentro de este (sus cambios llegan a todos los que lo usan)");
        if (ImGui::MenuItem("Desvincular prefab anidado", nullptr, false, origin && !origin->nested.empty() && !playing())) {
            std::string error;
            if (ecs::unlinkNestedPrefab(path, origin->nested, &error)) {
                forgetPrefabTexts();
                syncPrefabInstances();
                std::cout << "[Prefab] El prefab anidado pasa a ser parte propia del prefab\n";
            } else {
                std::cerr << "[Prefab] No se pudo desvincular: " << error << "\n";
            }
        }
        if (ImGui::MenuItem("Crear variante", nullptr, false, linked && !missing && !playing())) createPrefabVariantFromInstance(root);
    }
    if (ImGui::MenuItem("Seleccionar la raiz", nullptr, false, linked && root != entity)) selectOnly(root.uuid());
    if (ImGui::MenuItem("Mostrar el asset", nullptr, false, linked && !missing)) {
        current_folder_ = prefabPath(root.get<ecs::PrefabInstance>().prefab.uuid).parent_path();
        show_project_ = true;
    }
    ImGui::EndMenu();
}

// --- Anidados y variantes -----------------------------------------------------------

namespace {

// "<carpeta>/<base> Variante.crprefab" (o " Variante 2"... si ya existe).
std::filesystem::path variantPath(const std::filesystem::path& base_file) {
    const std::string stem = dialogs::utf8(base_file.stem()) + " Variante";
    std::filesystem::path path = base_file.parent_path() / dialogs::fromUtf8(stem + ecs::kPrefabExtension);
    for (int i = 2; std::filesystem::exists(path); ++i) {
        path = base_file.parent_path() / dialogs::fromUtf8(stem + " " + std::to_string(i) + ecs::kPrefabExtension);
    }
    return path;
}

}  // namespace

void EditorApp::forgetPrefabTexts() {
    prefab_texts_.clear();
    prefab_docs_.clear();
    prefab_origins_.clear();
    prefab_inherited_.clear();
    prefab_variant_bases_.clear();
    prefab_nested_roots_.clear();
    ++prefab_cache_epoch_;  // prefab_structured_: se vuelve a mirar la fecha de cada archivo
    prefab_stage_overrides_ = StageOverrides{};  // las diferencias en vivo se rehacen
}

const std::optional<ecs::PrefabOrigin>& EditorApp::cachedPrefabOrigin(const Uuid& prefab, const std::filesystem::path& path,
                                                                      const std::string& source) {
    prefabText(Uuid{});  // vacia las caches si cambio la base de datos (sin leer ningun prefab)
    const std::string key = prefab.toString() + "|" + source;
    auto it = prefab_origins_.find(key);
    if (it == prefab_origins_.end()) it = prefab_origins_.emplace(key, ecs::prefabEntityOrigin(path, source)).first;
    return it->second;
}

Uuid EditorApp::cachedPrefabVariantBase(const Uuid& prefab, const std::filesystem::path& path) {
    prefabText(Uuid{});  // (como arriba: el Proyecto lo pregunta por cada prefab que ensena)
    auto it = prefab_variant_bases_.find(prefab);
    if (it == prefab_variant_bases_.end()) it = prefab_variant_bases_.emplace(prefab, ecs::prefabVariantBase(ecs::readPrefabFileRaw(path))).first;
    return it->second;
}

void EditorApp::createPrefabVariantAsset(const std::filesystem::path& base_file) {
    if (!has_project_ || playing()) return;
    const std::filesystem::path path = variantPath(base_file);
    std::string error;
    if (!ecs::createPrefabVariant(base_file, path, &error)) {
        std::cerr << "[Prefab] No se pudo crear la variante: " << error << "\n";
        return;
    }
    std::cout << "[Prefab] Variante creada: " << dialogs::utf8(path.filename()) << " (hereda de "
              << dialogs::utf8(base_file.filename()) << ")\n";
    refreshDatabase();
}

void EditorApp::createPrefabVariantFromInstance(ecs::Entity root) {
    if (!root.valid() || !root.has<ecs::PrefabInstance>() || playing()) return;
    if (root == prefabStageRoot()) {
        // La raiz de la pestana es el prefab mismo, no una instancia suya.
        std::cerr << "[Prefab] En la pestana del prefab: Proyecto > clic derecho en el .crprefab > Crear variante\n";
        return;
    }
    const std::filesystem::path base = prefabPath(root.get<ecs::PrefabInstance>().prefab.uuid);
    if (base.empty()) {
        std::cerr << "[Prefab] El asset del prefab ya no existe\n";
        return;
    }
    const std::filesystem::path path = variantPath(base);
    std::string error;
    const std::string text = ecs::createVariantFromInstance(world_, root, base, path, &error);
    if (text.empty()) {
        std::cerr << "[Prefab] No se pudo crear la variante: " << error << "\n";
        return;
    }
    std::cout << "[Prefab] Variante creada desde la instancia: " << dialogs::utf8(path.filename()) << "\n";
    refreshDatabase();
    commit();
}

OverrideHook* EditorApp::inspectorOverrideHook(ecs::Entity entity, const std::string& component) {
    prefab_override_hook_ = OverrideHook{};
    prefab_override_fields_.clear();
    if (!has_project_ || !database_ || playing() || !entity.valid()) return nullptr;
    const ecs::Entity root = ecs::prefabRoot(entity);
    const ecs::PrefabLink* link = entity.tryGet<ecs::PrefabLink>();
    if (!root.valid() || link == nullptr || link->source.empty()) return nullptr;
    const Uuid prefab = root.get<ecs::PrefabInstance>().prefab.uuid;
    const std::filesystem::path path = prefabPath(prefab);
    if (path.empty()) return nullptr;
    const std::string prefix = link->source + "|" + component + "|";
    const bool in_prefab = root == prefabStageRoot();
    // En una instancia, sus cambios propios; en la pestana del prefab, sus
    // diferencias en vivo respecto a la base o a los anidados (sin guardar).
    for (const std::string& key : prefabOverrideKeys(root)) {
        if (key.rfind(prefix, 0) == 0) prefab_override_fields_.push_back(key.substr(prefix.size()));
    }
    if (prefab_override_fields_.empty()) return nullptr;
    // De donde viene la entidad (base de la variante o prefab anidado).
    const std::optional<ecs::PrefabOrigin>& origin = cachedPrefabOrigin(prefab, path, link->source);
    prefab_override_hook_.in_prefab = in_prefab;
    prefab_override_hook_.can_apply_base = origin.has_value() && !origin->file.empty();
    prefab_override_hook_.overridden = [this](const std::string& field) {
        return std::find(prefab_override_fields_.begin(), prefab_override_fields_.end(), field) != prefab_override_fields_.end();
    };
    return &prefab_override_hook_;
}

void EditorApp::inspectorOverrideAction(ecs::Entity entity, const std::string& component) {
    if (prefab_override_hook_.action == OverrideHook::Action::None) return;
    pending_override_ = PendingOverride{entity.uuid(), component, prefab_override_hook_.field, prefab_override_hook_.action, {}};
    prefab_override_hook_.action = OverrideHook::Action::None;
}

void EditorApp::runPrefabOverrideAction() {
    if (!pending_override_) return;
    const PendingOverride request = *pending_override_;
    pending_override_.reset();
    if (playing()) return;
    const ecs::Entity entity = world_.find(request.entity);
    const ecs::Entity root = ecs::prefabRoot(entity);
    const ecs::PrefabLink* link = entity.valid() ? entity.tryGet<ecs::PrefabLink>() : nullptr;
    if (!root.valid() || link == nullptr) return;
    const std::string key = !request.key.empty() ? request.key : link->source + "|" + request.component + "|" + request.field;
    runPrefabOverride(root, key, request.action);
}

void EditorApp::runPrefabOverride(ecs::Entity root, const std::string& key, OverrideHook::Action action) {
    if (playing() || !root.valid() || !root.has<ecs::PrefabInstance>() || action == OverrideHook::Action::None) return;
    const Uuid prefab = root.get<ecs::PrefabInstance>().prefab.uuid;
    const std::filesystem::path path = prefabPath(prefab);
    if (path.empty()) return;
    const std::string what = describeOverride(world_, root, key);
    std::string error;
    bool changed = false;
    if (root == prefabStageRoot()) {
        if (action == OverrideHook::Action::Revert) {
            changed = ecs::revertInheritedOverride(world_, root, key, path);
            if (!changed) std::cerr << "[Prefab] No se pudo revertir " << what << "\n";
        } else if (action == OverrideHook::Action::ApplyBase) {
            if (ecs::applyInheritedOverride(world_, root, key, path, &error)) {
                forgetPrefabTexts();
                ++prefab_edit_serial_;
                std::cout << "[Prefab] " << what << " aplicado a la base (la diferencia se va al guardar este prefab)\n";
            } else {
                std::cerr << "[Prefab] No se pudo aplicar a la base: " << error << "\n";
            }
        }
    } else if (action == OverrideHook::Action::Revert) {
        changed = ecs::revertOverride(world_, root, key, prefabText(prefab));
    } else {
        const bool to_base = action == OverrideHook::Action::ApplyBase;
        const std::string text = ecs::applyOverride(world_, root, key, path, to_base, &error);
        if (text.empty()) {
            std::cerr << "[Prefab] No se pudo aplicar " << what << ": " << error << "\n";
        } else {
            forgetPrefabTexts();
            prefab_texts_[prefab.toString()] = text;
            const int updated = ecs::syncOutdatedInstances(world_, [&](const Uuid& id) { return prefabText(id); });
            std::cout << "[Prefab] " << what << " aplicado " << (to_base ? "a la base" : "al prefab") << ", " << updated
                      << " instancia(s) actualizada(s)\n";
            changed = true;
        }
    }
    if (changed) commit();
}

bool EditorApp::prefabStructured(const Uuid& prefab) {
    prefabText(Uuid{});  // vacia las caches si cambio la base de datos (sin leer ningun prefab)
    if (!prefab.valid()) return false;
    PrefabStructure& entry = prefab_structured_[prefab];
    if (entry.epoch == prefab_cache_epoch_) return entry.structured;
    // Otra epoca (cambio algo en disco o se guardo un prefab): solo se vuelve
    // a leer si cambiaron la fecha o el tamano del archivo. Un prefab grande
    // (Valley) no se lee entero tras cada cambio de la base de datos.
    entry.epoch = prefab_cache_epoch_;
    const std::filesystem::path path = prefabPath(prefab);
    std::error_code ec;
    const std::filesystem::file_time_type stamp = path.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(path, ec);
    const std::uintmax_t size = path.empty() || ec ? 0 : std::filesystem::file_size(path, ec);
    if (path.empty() || ec) {
        entry = PrefabStructure{false, prefab_cache_epoch_, {}, 0};
        return false;
    }
    if (stamp != entry.stamp || size != entry.size) {
        entry.structured = ecs::prefabNeedsResolve(ecs::readPrefabFileRaw(path));
        entry.stamp = stamp;
        entry.size = size;
    }
    return entry.structured;
}

const ecs::PrefabOrigin* EditorApp::cachedNestedRoot(const Uuid& prefab, const std::string& source) {
    if (source.empty() || !prefabStructured(prefab)) return nullptr;  // (prefabStructured: caches al dia)
    auto it = prefab_nested_roots_.find(prefab);
    if (it == prefab_nested_roots_.end()) {
        const std::filesystem::path path = prefabPath(prefab);
        it = prefab_nested_roots_.emplace(prefab, path.empty() ? std::unordered_map<std::string, ecs::PrefabOrigin>{}
                                                                : ecs::prefabNestedRoots(path))
                 .first;
    }
    const auto found = it->second.find(source);
    return found != it->second.end() ? &found->second : nullptr;
}

const std::vector<std::string>& EditorApp::prefabOverrideKeys(ecs::Entity root) {
    static const std::vector<std::string> kNone;
    if (!root.valid() || !root.has<ecs::PrefabInstance>()) return kNone;
    if (root != prefabStageRoot()) return root.get<ecs::PrefabInstance>().overrides;
    const Uuid prefab = root.get<ecs::PrefabInstance>().prefab.uuid;
    if (!prefabStructured(prefab)) return kNone;  // uno de los de siempre no tiene base ni anidados
    StageOverrides& st = prefab_stage_overrides_;
    if (st.prefab != prefab || st.serial != prefab_edit_serial_ || st.structure != world_.structureVersion() || !st.baseline) {
        st.prefab = prefab;
        st.serial = prefab_edit_serial_;
        st.structure = world_.structureVersion();
        const std::filesystem::path path = prefabPath(prefab);
        st.baseline = path.empty() ? nullptr : ecs::parsePrefabBaseline(path);
        st.keys = st.baseline ? ecs::prefabStageOverrides(world_, root, *st.baseline) : std::vector<std::string>{};
    }
    return st.keys;
}

std::shared_ptr<const ecs::ParsedPrefab> EditorApp::prefabOverrideDocument(ecs::Entity root) {
    if (!root.valid() || !root.has<ecs::PrefabInstance>()) return nullptr;
    if (root == prefabStageRoot()) {
        prefabOverrideKeys(root);
        return prefab_stage_overrides_.baseline;
    }
    return prefabDocument(root.get<ecs::PrefabInstance>().prefab.uuid);
}

void EditorApp::drawPrefabStructureOverrides(ecs::Entity entity) {
    if (!has_project_ || !database_ || playing() || !entity.valid()) return;
    const ecs::Entity root = ecs::prefabRoot(entity);
    const ecs::PrefabLink* link = entity.tryGet<ecs::PrefabLink>();
    if (!root.valid() || link == nullptr || link->source.empty()) return;
    const std::vector<std::string>& keys = prefabOverrideKeys(root);
    if (keys.empty()) return;
    const bool in_prefab = root == prefabStageRoot();
    struct Row {
        std::string key;
        std::string label;
        bool base = false;
    };
    std::vector<Row> rows;
    const Uuid prefab = root.get<ecs::PrefabInstance>().prefab.uuid;
    const std::filesystem::path path = prefabPath(prefab);
    // El documento (nombres y padres de las borradas) solo si hay alguna.
    const bool removed_entities = std::any_of(keys.begin(), keys.end(), [](const std::string& key) {
        return key.size() > 2 && key.compare(key.size() - 2, 2, "|-") == 0;
    });
    const std::shared_ptr<const ecs::ParsedPrefab> doc = removed_entities ? prefabOverrideDocument(root) : nullptr;
    for (const ecs::PrefabStructureOverride& o : ecs::prefabStructureOverrides(keys, doc.get(), link->source)) {
        const bool component = o.kind == ecs::PrefabOverrideKey::Kind::RemovedComponent;
        rows.push_back(Row{o.key, (component ? "Componente quitado: " : "Hijo borrado: ") + (o.name.empty() ? std::string("(sin nombre)") : o.name),
                           false});
        // Aplicar a la base: si viene de una base o de un anidado. La raiz de
        // un anidado no se borra de su prefab (se borra la parte con Aplicar).
        const std::string source = o.key.substr(0, o.key.find('|'));
        const std::optional<ecs::PrefabOrigin>& origin =
            path.empty() || !prefabStructured(prefab) ? std::optional<ecs::PrefabOrigin>{} : cachedPrefabOrigin(prefab, path, source);
        rows.back().base = origin.has_value() && !origin->file.empty() && (component || origin->nested != source);
    }
    if (rows.empty()) return;
    ImGui::PushID("prefab_structure");
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kPrefabBlue),
                       in_prefab ? "Diferencias de estructura con la base:" : "Cambios de estructura de la instancia:");
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Row& row = rows[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::BulletText("%s", row.label.c_str());
        OverrideHook::Action action = OverrideHook::Action::None;
        ImGui::SameLine();
        if (ImGui::SmallButton("Revertir")) action = OverrideHook::Action::Revert;
        ImGui::SetItemTooltip(in_prefab ? "Vuelve a ponerlo como lo da la base o el prefab anidado"
                                        : "Vuelve a ponerlo como esta en el prefab");
        if (!in_prefab) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Aplicar")) action = OverrideHook::Action::Apply;
            ImGui::SetItemTooltip("Tambien en el prefab (y en todas sus instancias)");
        }
        if (row.base) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Aplicar a la base")) action = OverrideHook::Action::ApplyBase;
            ImGui::SetItemTooltip("En la base de la variante o en el prefab anidado del que viene");
        }
        if (action != OverrideHook::Action::None) pending_override_ = PendingOverride{entity.uuid(), {}, {}, action, row.key};
        ImGui::PopID();
    }
    ImGui::PopID();
}

void EditorApp::drawPrefabComponentMark(ecs::Entity entity, const std::string& component, ImVec2 header_min, ImVec2 header_max) {
    if (!has_project_ || playing() || !entity.valid()) return;
    const ecs::PrefabLink* link = entity.tryGet<ecs::PrefabLink>();
    const ecs::Entity root = link != nullptr ? ecs::prefabRoot(entity) : ecs::Entity{};
    if (!root.valid()) return;
    const std::vector<std::string>& keys = prefabOverrideKeys(root);
    if (std::find(keys.begin(), keys.end(), link->source + "|+" + component) == keys.end()) return;
    // Barra azul a la izquierda de la cabecera (componente anadido), como los campos.
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(header_min.x, header_min.y + 2.0f), ImVec2(header_min.x + 3.0f, header_max.y - 2.0f),
                                              kPrefabBlue);
}

void EditorApp::drawPrefabComponentMenu(ecs::Entity entity, const std::string& component) {
    if (!has_project_ || playing() || !entity.valid()) return;
    const ecs::PrefabLink* link = entity.tryGet<ecs::PrefabLink>();
    const ecs::Entity root = link != nullptr ? ecs::prefabRoot(entity) : ecs::Entity{};
    if (!root.valid()) return;
    const std::string key = link->source + "|+" + component;
    const std::vector<std::string>& keys = prefabOverrideKeys(root);
    if (std::find(keys.begin(), keys.end(), key) == keys.end()) return;
    const bool in_prefab = root == prefabStageRoot();
    const Uuid prefab = root.get<ecs::PrefabInstance>().prefab.uuid;
    const std::filesystem::path path = prefabPath(prefab);
    const std::optional<ecs::PrefabOrigin> origin =
        path.empty() || !prefabStructured(prefab) ? std::nullopt : cachedPrefabOrigin(prefab, path, link->source);
    ImGui::Separator();
    ImGui::TextDisabled(in_prefab ? "Prefab: anadido respecto a la base" : "Prefab: componente anadido en la instancia");
    OverrideHook::Action action = OverrideHook::Action::None;
    if (ImGui::MenuItem("Revertir (quitarlo)")) action = OverrideHook::Action::Revert;
    if (!in_prefab && ImGui::MenuItem("Aplicar al prefab")) action = OverrideHook::Action::Apply;
    if (origin && !origin->file.empty() && ImGui::MenuItem("Aplicar a la base")) action = OverrideHook::Action::ApplyBase;
    if (action != OverrideHook::Action::None) pending_override_ = PendingOverride{entity.uuid(), {}, {}, action, key};
}

namespace {

// Parte anidada: una caja dentro de otra (el prefab de dentro).
void drawNestedGlyph(ImDrawList* draw, ImVec2 p, float s, ImU32 color) {
    const float t = std::max(1.0f, s * 0.09f);
    draw->AddRect(ImVec2(p.x + s * 0.06f, p.y + s * 0.06f), ImVec2(p.x + s * 0.94f, p.y + s * 0.94f), color, s * 0.12f, 0, t);
    draw->AddRectFilled(ImVec2(p.x + s * 0.30f, p.y + s * 0.30f), ImVec2(p.x + s * 0.70f, p.y + s * 0.70f), color, s * 0.08f);
}

// Variante: la caja de la base (contorno) y la suya delante, con la flecha que las une.
void drawVariantGlyph(ImDrawList* draw, ImVec2 p, float s, ImU32 color) {
    const float t = std::max(1.0f, s * 0.08f);
    draw->AddRect(ImVec2(p.x + s * 0.04f, p.y + s * 0.04f), ImVec2(p.x + s * 0.56f, p.y + s * 0.56f), color, s * 0.08f, 0, t);
    draw->AddRectFilled(ImVec2(p.x + s * 0.42f, p.y + s * 0.42f), ImVec2(p.x + s * 0.96f, p.y + s * 0.96f), color, s * 0.08f);
    draw->AddLine(ImVec2(p.x + s * 0.30f, p.y + s * 0.62f), ImVec2(p.x + s * 0.30f, p.y + s * 0.80f), color, t);
    draw->AddLine(ImVec2(p.x + s * 0.30f, p.y + s * 0.80f), ImVec2(p.x + s * 0.40f, p.y + s * 0.80f), color, t);
}

}  // namespace

bool EditorApp::drawPrefabEntityIcon(ImDrawList* draw, ecs::Entity entity, ImVec2 pos, float size, ImU32 tint) {
    const ecs::PrefabLink* link = entity.valid() ? entity.tryGet<ecs::PrefabLink>() : nullptr;
    if (link == nullptr || link->source.empty() || entity.has<ecs::PrefabInstance>() || !database_) return false;
    const ecs::Entity root = ecs::prefabRoot(entity);
    if (!root.valid()) return false;
    // Todas las raices anidadas del prefab salen de una vez (cache): una fila
    // de la Jerarquia no resuelve el prefab (antes, una vez por fila). Un
    // prefab de los de siempre no se consulta (prefabStructured).
    const ecs::PrefabOrigin* origin = cachedNestedRoot(root.get<ecs::PrefabInstance>().prefab.uuid, link->source);
    if (origin == nullptr) return false;
    const ImU32 color = (tint & 0xFF000000u) | (IM_COL32(170, 150, 255, 0) & 0x00FFFFFFu);
    drawNestedGlyph(draw, pos, size, color);
    if (ImGui::IsMouseHoveringRect(pos, ImVec2(pos.x + size, pos.y + size))) {
        ImGui::SetTooltip("Prefab anidado: %s", origin->file.empty() ? "(perdido)" : dialogs::utf8(origin->file.stem()).c_str());
    }
    return true;
}

bool EditorApp::drawPrefabAssetIcon(ImDrawList* draw, const Uuid& prefab, const std::filesystem::path& path, ImVec2 pos, float size,
                                    ImU32 tint) {
    if (!database_ || path.empty() || !prefabStructured(prefab)) return false;
    if (!cachedPrefabVariantBase(prefab, path).valid()) return false;
    drawVariantGlyph(draw, pos, size, tint);
    return true;
}

void EditorApp::drawPrefabBaseMenu(const Uuid& prefab, const std::filesystem::path& path) {
    if (!database_ || path.empty()) return;
    const bool variant = prefabStructured(prefab) && cachedPrefabVariantBase(prefab, path).valid();
    if (!ImGui::BeginMenu("Cambiar la base", variant && !playing())) {
        if (variant) ImGui::SetItemTooltip("Otra base para esta variante: da lo mismo que ahora y hereda lo que coincida");
        return;
    }
    const Uuid current = cachedPrefabVariantBase(prefab, path);
    std::filesystem::path chosen;
    for (const assets::AssetInfo& info : database_->all()) {
        if (info.type != assets::AssetType::Prefab || info.uuid == prefab || info.path.empty()) continue;
        if (ImGui::MenuItem(info.name.c_str(), nullptr, info.uuid == current)) {
            chosen = info.path.is_absolute() ? info.path : database_->root() / info.path;
        }
    }
    ImGui::EndMenu();
    if (chosen.empty()) return;
    std::string error;
    if (ecs::setPrefabVariantBase(path, chosen, &error)) {
        forgetPrefabTexts();
        syncPrefabInstances();
        std::cout << "[Prefab] " << dialogs::utf8(path.stem()) << " es ahora variante de " << dialogs::utf8(chosen.stem()) << "\n";
    } else {
        std::cerr << "[Prefab] No se pudo cambiar la base: " << error << "\n";
    }
}

// --- Herramientas MCP: variantes, anidados y cambios propios ----------------------------

std::string EditorApp::prefabMcpTool(const std::string& name, const std::string& args_json, std::string& error) {
    using nlohmann::json;
    const json args = json::parse(args_json, nullptr, false);
    const auto str = [&](const char* key) {
        return args.is_object() && args.contains(key) && args[key].is_string() ? args[key].get<std::string>() : std::string{};
    };
    if (playing()) {
        error = "sal del modo Play para cambiar prefabs";
        return {};
    }
    // Un prefab del proyecto por UUID, ruta (relativa a Assets) o nombre, en
    // ese orden: un nombre repetido no gana a una ruta o un UUID exactos.
    const auto prefabArg = [&](const char* key, Uuid& uuid, std::filesystem::path& path) {
        const std::string wanted = str(key);
        if (wanted.empty() || !database_) return false;
        const Uuid wanted_uuid = Uuid::parse(wanted);
        for (int pass = 0; pass < 3; ++pass) {
            for (const assets::AssetInfo& info : database_->all()) {
                if (info.type != assets::AssetType::Prefab || info.path.empty()) continue;
                const std::filesystem::path abs = info.path.is_absolute() ? info.path : database_->root() / info.path;
                const bool match = pass == 0   ? wanted_uuid.valid() && info.uuid == wanted_uuid
                                   : pass == 1 ? assetRelative(abs) == wanted
                                               : info.name == wanted || dialogs::utf8(abs.filename()) == wanted ||
                                                     dialogs::utf8(abs.stem()) == wanted;
                if (match) {
                    uuid = info.uuid;
                    path = abs;
                    return true;
                }
            }
        }
        return false;
    };
    const auto entityArg = [&](const char* key) -> ecs::Entity {
        const std::string text = str(key);
        if (text.empty()) return {};
        if (const Uuid u = Uuid::parse(text); u.valid()) {
            if (ecs::Entity e = world_.find(u); e.valid()) return e;
        }
        return world_.findByName(text);
    };
    const auto keyJson = [&](ecs::Entity root, const std::string& key) {
        const std::optional<ecs::PrefabOverrideKey> k = ecs::parsePrefabOverrideKey(key);
        static constexpr const char* kKinds[] = {"field", "info", "added_component", "removed_component", "removed_entity"};
        json out = {{"key", key},
                    {"kind", k ? kKinds[static_cast<int>(k->kind)] : "?"},
                    {"description", describeOverride(world_, root, key)}};
        // Una entidad borrada ya no esta en el mundo: su nombre y su padre, del documento.
        if (k && k->kind == ecs::PrefabOverrideKey::Kind::RemovedEntity) {
            if (const std::shared_ptr<const ecs::ParsedPrefab> doc = prefabOverrideDocument(root)) {
                out["name"] = ecs::prefabRecordName(*doc, k->source);
                out["parent"] = ecs::prefabRecordParent(*doc, k->source);
            }
        }
        return out;
    };
    Uuid uuid;
    std::filesystem::path path;

    if (name == "prefab_create_variant") {
        if (ecs::Entity e = entityArg("entity"); e.valid()) {
            const ecs::Entity root = ecs::prefabRoot(e);
            if (!root.valid()) {
                error = "la entidad no es parte de una instancia de prefab";
                return {};
            }
            if (root == prefabStageRoot()) {
                error = "la raiz de la pestana del prefab no; usa prefab con el asset";
                return {};
            }
            const Uuid before = root.get<ecs::PrefabInstance>().prefab.uuid;
            createPrefabVariantFromInstance(root);
            // Si no se pudo, la instancia sigue siendo de su prefab de antes.
            const Uuid now = root.valid() && root.has<ecs::PrefabInstance>() ? root.get<ecs::PrefabInstance>().prefab.uuid : Uuid{};
            const std::filesystem::path made = now.valid() && now != before ? prefabPath(now) : std::filesystem::path{};
            if (made.empty()) {
                error = "no se pudo crear la variante (mira get_console)";
                return {};
            }
            return json{{"variant", assetRelative(made)}, {"base", assetRelative(prefabPath(before))}, {"instance", root.name()}}.dump();
        }
        if (!prefabArg("prefab", uuid, path)) {
            error = "pasa prefab (nombre, ruta o UUID) o entity (una instancia)";
            return {};
        }
        // Nombre pedido (sin la extension) o "<base> Variante"; con " 2", " 3"...
        // si ya hay uno: nunca se pisa un archivo.
        std::string stem = str("name");
        if (stem.size() > std::strlen(ecs::kPrefabExtension) &&
            stem.compare(stem.size() - std::strlen(ecs::kPrefabExtension), std::string::npos, ecs::kPrefabExtension) == 0) {
            stem.resize(stem.size() - std::strlen(ecs::kPrefabExtension));
        }
        if (stem.empty()) stem = dialogs::utf8(path.stem()) + " Variante";
        if (stem.find_first_of("/\\:") != std::string::npos) {
            error = "name es solo el nombre del archivo (va al lado de la base)";
            return {};
        }
        std::filesystem::path target = path.parent_path() / dialogs::fromUtf8(stem + ecs::kPrefabExtension);
        std::error_code exists_error;
        for (int i = 2; std::filesystem::exists(target, exists_error); ++i) {
            target = path.parent_path() / dialogs::fromUtf8(stem + " " + std::to_string(i) + ecs::kPrefabExtension);
        }
        if (!ecs::createPrefabVariant(path, target, &error)) return {};
        refreshDatabase();
        return json{{"variant", assetRelative(target)}, {"base", assetRelative(path)}}.dump();
    }
    if (name == "prefab_set_base") {
        Uuid base_uuid;
        std::filesystem::path base_path;
        if (!prefabArg("prefab", uuid, path) || !prefabArg("base", base_uuid, base_path)) {
            error = "pasa prefab (la variante) y base";
            return {};
        }
        if (!ecs::setPrefabVariantBase(path, base_path, &error)) return {};
        forgetPrefabTexts();
        syncPrefabInstances();
        return json{{"variant", assetRelative(path)}, {"base", assetRelative(base_path)}}.dump();
    }
    if (name == "prefab_detach_variant") {
        if (!prefabArg("prefab", uuid, path)) {
            error = "pasa prefab";
            return {};
        }
        if (!ecs::detachPrefabVariant(path, &error)) return {};
        forgetPrefabTexts();
        syncPrefabInstances();
        return json{{"prefab", assetRelative(path)}, {"variant", false}}.dump();
    }
    if (name == "prefab_nest") {
        Uuid child_uuid;
        std::filesystem::path child_path;
        if (!prefabArg("prefab", uuid, path) || !prefabArg("child", child_uuid, child_path)) {
            error = "pasa prefab (el que lo contiene) y child (el que se anida)";
            return {};
        }
        std::string parent;
        if (const std::string wanted = str("parent"); !wanted.empty()) {
            const std::shared_ptr<const ecs::ParsedPrefab> doc = prefabDocument(uuid);
            parent = doc ? ecs::findPrefabRecord(*doc, wanted) : std::string{};
            if (parent.empty()) {
                error = "el prefab no tiene la entidad " + wanted;
                return {};
            }
        }
        const std::string nested = ecs::addNestedPrefab(path, child_path, parent, &error);
        if (nested.empty()) return {};
        forgetPrefabTexts();
        syncPrefabInstances();
        return json{{"prefab", assetRelative(path)}, {"child", assetRelative(child_path)}, {"nested", nested}}.dump();
    }
    if (name == "prefab_unlink_nested") {
        if (!prefabArg("prefab", uuid, path)) {
            error = "pasa prefab";
            return {};
        }
        const std::shared_ptr<const ecs::ParsedPrefab> doc = prefabDocument(uuid);
        const std::string id = doc ? ecs::findPrefabRecord(*doc, str("entity")) : std::string{};
        const std::optional<ecs::PrefabOrigin> origin = id.empty() ? std::nullopt : ecs::prefabEntityOrigin(path, id);
        if (!origin || origin->nested.empty()) {
            error = "esa entidad no es parte de un prefab anidado";
            return {};
        }
        if (!ecs::unlinkNestedPrefab(path, origin->nested, &error)) return {};
        forgetPrefabTexts();
        syncPrefabInstances();
        return json{{"prefab", assetRelative(path)}, {"unlinked", origin->nested}}.dump();
    }
    // Lo demas, sobre una instancia (o la raiz de la pestana del prefab).
    const ecs::Entity e = entityArg("entity");
    const ecs::Entity root = ecs::prefabRoot(e);
    if (!root.valid()) {
        error = "pasa entity: un objeto de una instancia de prefab";
        return {};
    }
    if (name == "prefab_overrides") {
        json list = json::array();
        for (const std::string& key : prefabOverrideKeys(root)) list.push_back(keyJson(root, key));
        const Uuid prefab = root.get<ecs::PrefabInstance>().prefab.uuid;
        const std::filesystem::path file = prefabPath(prefab);
        return json{{"instance", root.name()},
                    {"prefab", file.empty() ? json(nullptr) : json(assetRelative(file))},
                    {"in_prefab_tab", root == prefabStageRoot()},
                    {"variant_of", prefabStructured(prefab) && cachedPrefabVariantBase(prefab, file).valid()
                                       ? json(assetRelative(prefabPath(cachedPrefabVariantBase(prefab, file))))
                                       : json(nullptr)},
                    {"overrides", list}}
            .dump();
    }
    if (name == "prefab_override") {
        const std::string key = str("key");
        const std::string action = str("action");
        const std::vector<std::string>& keys = prefabOverrideKeys(root);
        if (std::find(keys.begin(), keys.end(), key) == keys.end()) {
            error = "esa clave no es un cambio propio de la instancia (usa prefab_overrides)";
            return {};
        }
        const OverrideHook::Action a = action == "revert"       ? OverrideHook::Action::Revert
                                       : action == "apply"      ? OverrideHook::Action::Apply
                                       : action == "apply_base" ? OverrideHook::Action::ApplyBase
                                                                : OverrideHook::Action::None;
        if (a == OverrideHook::Action::None || (a == OverrideHook::Action::Apply && root == prefabStageRoot())) {
            error = "action: revert, apply o apply_base (en la pestana del prefab: revert o apply_base)";
            return {};
        }
        runPrefabOverride(root, key, a);
        flushCommit();
        const std::vector<std::string>& now = prefabOverrideKeys(root);
        const bool done = std::find(now.begin(), now.end(), key) == now.end();
        if (!done) {
            error = "no se pudo (mira get_console)";
            return {};
        }
        json left = json::array();
        for (const std::string& k : now) left.push_back(keyJson(root, k));
        return json{{"done", key}, {"overrides", left}}.dump();
    }
    if (name == "prefab_apply") {
        applyPrefab(root);
        return json{{"instance", root.name()}, {"overrides", root.get<ecs::PrefabInstance>().overrides.size()}}.dump();
    }
    if (name == "prefab_revert") {
        revertPrefab(root);
        return json{{"instance", root.name()}, {"overrides", root.get<ecs::PrefabInstance>().overrides.size()}}.dump();
    }
    error = "herramienta desconocida: " + name;
    return {};
}

}  // namespace cramion::editor
