#include "CramionCore/asset/AssetDatabase.h"
#include <CramionFX/core/ContentHash.h>
#include <CramionFX/core/Vfs.h>

#include "CrData.h"
#include "Primitives.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <string_view>
#include <thread>
#include <type_traits>

namespace cramion::assets {

namespace {

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// El texto de `key` en el objeto de fuera de un JSON, recorriendolo sin construirlo.
// Nada si no esta, si no es un texto o si el archivo no termina bien (cortado).
std::optional<std::string_view> outerText(std::string_view text, std::string_view key) {
    std::optional<std::string_view> found;
    int depth = 0;
    bool name = false;    // lo siguiente entre comillas (en el de fuera) es un nombre
    bool ours = false;    // y lo siguiente, el valor de `key`
    bool closed = false;
    for (std::size_t i = text.starts_with("\xEF\xBB\xBF") ? 3 : 0; i < text.size(); ++i) {
        const char c = text[i];
        if (depth == 0) {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
            if (closed || c != '{') return std::nullopt;
            depth = 1;
            name = true;
            continue;
        }
        if (c == '"') {
            const std::size_t begin = ++i;
            while (i < text.size() && text[i] != '"') i += text[i] == '\\' ? 2 : 1;
            if (i >= text.size()) return std::nullopt;
            if (depth != 1) continue;
            const std::string_view word = text.substr(begin, i - begin);
            if (name) {
                ours = word == key;
                name = false;
            } else if (ours) {
                found = word;
                ours = false;
            }
        } else if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            closed = --depth == 0;
        } else if (c == ',' && depth == 1) {
            name = true;
            ours = false;
        }
    }
    return closed ? found : std::nullopt;
}

// Un JSON mas grande que esto no se construye entero para sacar su UUID (una escena de
// 60 MB era medio segundo, a la vez que otro hilo la leia de verdad).
constexpr std::uintmax_t kBigJson = std::uintmax_t{1} << 20;

// El UUID de una escena esta en su JSON (campo "uuid"). Se lee el archivo
// entero: las escenas son pequenas comparadas con los modelos. Los
// .cranimator igual; de los .cranim solo la primera linea (la cabecera).
std::optional<AssetInfo> sceneInfo(const std::filesystem::path& file,
                                   AssetType type = AssetType::Scene, bool first_line_only = false) {
    std::string uuid_text;
    std::error_code error;
    if (!first_line_only && vfs::file_size(file, error) > kBigJson && !error) {
        std::string text;
        if (!vfs::readFile(file, text)) return std::nullopt;
        const std::optional<std::string_view> found = outerText(text, "uuid");
        if (!found) return std::nullopt;
        uuid_text = *found;
    } else {
        vfs::ifstream in(file, std::ios::binary);
        if (!in) {
            return std::nullopt;
        }
        nlohmann::json json;
        if (first_line_only) {
            std::string line;
            std::getline(in, line);
            json = nlohmann::json::parse(line, nullptr, /*allow_exceptions=*/false);
        } else {
            json = nlohmann::json::parse(in, nullptr, /*allow_exceptions=*/false);
        }
        if (json.is_discarded() || !json.is_object() || !json.contains("uuid") ||
            !json["uuid"].is_string()) {
            return std::nullopt;
        }
        uuid_text = json["uuid"].get<std::string>();
    }
    const Uuid uuid = Uuid::parse(uuid_text);
    if (!uuid.valid()) {
        return std::nullopt;
    }
    AssetInfo info{};
    info.uuid = uuid;
    info.type = type;
    info.name = crdata::utf8(file.stem());
    info.path = file;
    return info;
}

// Tipos de JSON con UUID: extension, tipo, solo la 1a linea y nombre para el aviso.
struct JsonKind {
    const char* extension;
    AssetType type;
    bool first_line_only;
    const char* label;
};
constexpr JsonKind kJsonKinds[] = {
    {".crscene", AssetType::Scene, false, "Escena sin UUID o con JSON danado"},
    {".cranimator", AssetType::AnimatorController, false, "Animacion sin UUID o danada"},
    {".cranim", AssetType::AnimationClip, true, "Animacion sin UUID o danada"},
    {".crprefab", AssetType::Prefab, false, "Prefab sin UUID o danado"},
    {".crdialog", AssetType::Dialogue, false, "Dialogo sin UUID o danado"},
    {".crfsm", AssetType::StateMachine, false, "Maquina de estados sin UUID o danada"},
    {".crmmdb", AssetType::MotionDatabase, false, "Base de Motion Matching sin UUID o danada"},
    {".crbt", AssetType::BehaviorTree, false, "Behavior Tree sin UUID o danado"},
    {".crvfx", AssetType::VisualEffect, false, "Efecto VFX sin UUID o danado"},
    // 1a linea: cabecera JSON (uuid); despues los trozos.
    {".crfracture", AssetType::Fracture, true, "Fractura sin UUID o danada"},
    {".crrt", AssetType::RenderTexture, false, "Render Texture sin UUID o danado"},
    {".crmat", AssetType::Material, false, "Material sin UUID o danado"},
    {".crmask", AssetType::BoneMask, false, "Mascara de huesos sin UUID o danada"},
};

// La extension es la de un asset (lo que readAsset puede leer).
bool assetExtension(const std::filesystem::path& file) {
    const std::string extension = lower(file.extension().string());
    if (extension == crdata::kExtension) return true;
    for (const JsonKind& kind : kJsonKinds) {
        if (extension == kind.extension) return true;
    }
    return false;
}

// El asset de un archivo (sin tamano) o nada si no es un asset; avisa de los
// danados. Lo usan el recorrido completo y el incremental.
std::optional<AssetInfo> readAsset(const std::filesystem::path& file) {
    const std::string extension = lower(file.extension().string());
    if (extension == crdata::kExtension) {
        if (const auto header = crdata::readHeader(file)) {
            AssetInfo a{};
            a.uuid = header->uuid;
            a.type = header->type;
            a.name = crdata::utf8(file.stem());
            a.path = file;
            a.source = crdata::fromUtf8(header->source);
            return a;
        }
        std::cerr << "[Assets] " << crdata::utf8(file.filename())
                  << " no es un .crdata valido (o es de otra version): se ignora\n";
        return std::nullopt;
    }
    for (const JsonKind& kind : kJsonKinds) {
        if (extension != kind.extension) continue;
        std::optional<AssetInfo> info = sceneInfo(file, kind.type, kind.first_line_only);
        if (!info) std::cerr << "[Assets] " << kind.label << ": " << crdata::utf8(file.filename()) << "\n";
        return info;
    }
    return std::nullopt;
}

// Clave de una ruta para comparar (separadores y, en Windows, mayusculas: el
// sistema de archivos no las distingue).
std::string pathKey(const std::filesystem::path& path) {
    std::string text = crdata::utf8(path.lexically_normal());
    std::replace(text.begin(), text.end(), '\\', '/');
#if defined(_WIN32)
    text = lower(std::move(text));
#endif
    while (text.size() > 1 && text.back() == '/') text.pop_back();
    return text;
}

// `key` es `root` o esta dentro (las dos con pathKey).
bool insideKey(const std::string& key, const std::string& root) {
    return key == root || (key.size() > root.size() && key.compare(0, root.size(), root) == 0 && key[root.size()] == '/');
}

// `read(i)` para cada i, en varios hilos si son muchos (abrir archivos es esperar).
void forEachFile(std::size_t count, const std::function<void(std::size_t)>& read) {
    std::atomic<std::size_t> next{0};
    const auto worker = [&] {
        for (std::size_t i = next++; i < count; i = next++) read(i);
    };
    const std::size_t workers =
        count < 64 ? 1 : std::min<std::size_t>(std::clamp(std::thread::hardware_concurrency(), 1u, 8u), count / 32);
    std::vector<std::thread> threads;
    for (std::size_t w = 1; w < workers; ++w) threads.emplace_back(worker);
    worker();
    for (std::thread& t : threads) t.join();
}

std::optional<AssetInfo> readAssetNoThrow(const std::filesystem::path& file) {
    try {
        return readAsset(file);
    } catch (const std::exception& e) {
        std::cerr << "[Assets] " << crdata::utf8(file.filename()) << ": " << e.what() << "\n";
        return std::nullopt;
    }
}

// --- El indice guardado (setIndexFile) ------------------------------------------
//
// La firma, la version y cuantos; de cada asset su tamano, su fecha, su UUID, su tipo,
// su ruta dentro de Assets y el archivo del que se importo; al final, la huella de todo
// (uno a medias no vale). Si cambia lo que saca readAsset, subir la version.
constexpr char kIndexMagic[8] = {'C', 'R', 'A', 'I', 'N', 'D', 'E', 'X'};
constexpr std::uint32_t kIndexVersion = 1;
constexpr std::uint64_t kIndexSeed = 0x41535345545331ull;

struct IndexEntry {
    std::uint64_t size = 0;
    std::int64_t time = 0;
    Uuid uuid{};
    std::uint32_t type = 0;
    std::string source;
};
using Index = std::unordered_map<std::string, IndexEntry>;  // por indexKey

std::int64_t indexTime(const std::filesystem::file_time_type& time) {
    return static_cast<std::int64_t>(time.time_since_epoch().count());
}

// La ruta dentro de Assets (en Windows, sin distinguir mayusculas).
std::string indexKey(std::string inside) {
    std::replace(inside.begin(), inside.end(), '\\', '/');
    return vfs::foldCase(std::move(inside));
}

class IndexWriter {
public:
    template <typename T>
    void put(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        bytes_.append(reinterpret_cast<const char*>(&value), sizeof(T));
    }
    void put(const std::string& text) {
        put(static_cast<std::uint32_t>(text.size()));
        bytes_ += text;
    }
    void entry(const std::string& key, const IndexEntry& e) {
        put(e.size);
        put(e.time);
        put(e.uuid.high);
        put(e.uuid.low);
        put(e.type);
        put(key);
        put(e.source);
    }
    // A un .tmp y renombrar: nunca queda a medias con el nombre bueno.
    bool save(const std::filesystem::path& file) {
        put(core::hashBytes(bytes_.data(), bytes_.size(), kIndexSeed));
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::filesystem::path temporary = file;
        temporary += ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            out.write(bytes_.data(), static_cast<std::streamsize>(bytes_.size()));
            if (!out) return false;
        }
        std::filesystem::rename(temporary, file, ec);
        if (ec) std::filesystem::remove(temporary, ec);
        return !ec;
    }

private:
    std::string bytes_;
};

class IndexReader {
public:
    explicit IndexReader(std::string_view bytes) : bytes_(bytes) {}
    template <typename T>
    T get() {
        static_assert(std::is_trivially_copyable_v<T>);
        T value{};
        if (!take(sizeof(T))) return value;
        std::memcpy(&value, bytes_.data() + at_ - sizeof(T), sizeof(T));
        return value;
    }
    std::string text() {
        const std::size_t size = get<std::uint32_t>();
        return take(size) ? std::string(bytes_.substr(at_ - size, size)) : std::string{};
    }
    bool ok() const { return ok_; }

private:
    bool take(std::size_t size) {
        ok_ = ok_ && size <= bytes_.size() - at_;
        if (ok_) at_ += size;
        return ok_;
    }
    std::string_view bytes_;
    std::size_t at_ = 0;
    bool ok_ = true;
};

Index readIndex(const std::filesystem::path& file) {
    Index index;
    std::string bytes;
    std::error_code ec;
    if (file.empty() || !vfs::exists(file, ec) || !vfs::readFile(file, bytes)) return index;
    std::uint64_t print = 0;
    if (bytes.size() < sizeof(kIndexMagic) + sizeof(print) || std::memcmp(bytes.data(), kIndexMagic, sizeof(kIndexMagic)) != 0) {
        return index;
    }
    const std::size_t size = bytes.size() - sizeof(print);
    std::memcpy(&print, bytes.data() + size, sizeof(print));
    if (print != core::hashBytes(bytes.data(), size, kIndexSeed)) return index;
    IndexReader in(std::string_view(bytes).substr(sizeof(kIndexMagic), size - sizeof(kIndexMagic)));
    if (in.get<std::uint32_t>() != kIndexVersion) return index;
    const std::uint32_t count = in.get<std::uint32_t>();
    for (std::uint32_t i = 0; i < count && in.ok(); ++i) {
        IndexEntry e;
        e.size = in.get<std::uint64_t>();
        e.time = in.get<std::int64_t>();
        e.uuid.high = in.get<std::uint64_t>();
        e.uuid.low = in.get<std::uint64_t>();
        e.type = in.get<std::uint32_t>();
        std::string key = in.text();
        e.source = in.text();
        if (in.ok()) index.insert_or_assign(std::move(key), std::move(e));
    }
    if (!in.ok()) index.clear();
    return index;
}

IndexWriter startIndex(std::size_t count) {
    IndexWriter out;
    out.put(kIndexMagic);
    out.put(kIndexVersion);
    out.put(static_cast<std::uint32_t>(count));
    return out;
}

IndexEntry indexEntry(const AssetInfo& info, std::uint64_t size, std::int64_t time) {
    return IndexEntry{size, time, info.uuid, static_cast<std::uint32_t>(info.type), crdata::utf8(info.source)};
}

}  // namespace

void AssetDatabase::setIndexFile(std::filesystem::path file, bool shipped) {
    index_file_ = std::move(file);
    index_shipped_ = shipped;
}

bool AssetDatabase::writeIndex(const std::filesystem::path& file,
                               const std::vector<std::pair<std::filesystem::path, std::string>>& assets) {
    std::vector<std::optional<AssetInfo>> infos(assets.size());
    forEachFile(assets.size(), [&](std::size_t i) {
        if (assetExtension(assets[i].first)) infos[i] = readAssetNoThrow(assets[i].first);
    });
    IndexWriter out = startIndex(static_cast<std::size_t>(std::count_if(infos.begin(), infos.end(), [](const auto& i) { return i.has_value(); })));
    for (std::size_t i = 0; i < assets.size(); ++i) {
        if (!infos[i]) continue;
        std::error_code ec;
        const std::uintmax_t size = vfs::file_size(assets[i].first, ec);
        out.entry(indexKey(assets[i].second), indexEntry(*infos[i], ec ? 0 : size, 0));
    }
    return out.save(file);
}

void AssetDatabase::open(const std::filesystem::path& assets_root) {
    root_ = assets_root;
    std::error_code error;
    std::filesystem::create_directories(root_, error);
    refresh();
}

void AssetDatabase::close() {
    root_.clear();
    assets_.clear();
    by_uuid_.clear();
    stamps_.clear();
}

void AssetDatabase::reindex() {
    by_uuid_.clear();
    by_uuid_.reserve(assets_.size());
    for (std::size_t i = 0; i < assets_.size(); ++i) by_uuid_.emplace(assets_[i].uuid, i);
}

void AssetDatabase::refresh() {
    assets_.clear();
    by_uuid_.clear();
    stamps_.clear();
    index_use_ = IndexUse{};

    // Integrados primero (sin archivo).
    for (const AssetInfo& builtin : primitives::builtinInfos()) {
        by_uuid_.emplace(builtin.uuid, assets_.size());
        assets_.push_back(builtin);
    }
    if (root_.empty()) {
        return;
    }

    // Primero la lista de archivos (barato) y despues sus cabeceras en varios
    // hilos (3.1): con el paquete montado (modo directo, PackMount.h) cada
    // cabecera descomprime el principio de su archivo, y en disco se abren
    // miles de archivos. El resultado no depende de los hilos: los repetidos
    // se resuelven en el orden del recorrido, como antes.
    // Lo que ya esta en el indice (setIndexFile) no se abre (4.2).
    struct Found {
        std::filesystem::path file;
        std::uintmax_t size = 0;
        std::filesystem::file_time_type time{};
        std::string key;  // en el indice
        std::optional<AssetInfo> info;
    };
    const Index index = readIndex(index_file_);
    const bool indexed = !index_file_.empty();
    // (las rutas del recorrido empiezan por la carpeta tal cual)
    const std::filesystem::path::string_type& base = root_.native();
    const std::size_t inside = base.size() + (base.empty() || base.back() == '/' || base.back() == '\\' ? 0 : 1);
    std::vector<Found> found;
    std::error_code error;
    vfs::recursive_directory_iterator it(
        root_, std::filesystem::directory_options::skip_permission_denied, error);
    for (; !error && it != vfs::recursive_directory_iterator(); it.increment(error)) {
        if (!it->is_regular_file(error)) {
            continue;
        }
        if (!assetExtension(it->path())) {
            continue;
        }
        Found f;
        f.file = it->path();
        std::error_code fe;
        f.size = it->file_size(fe);
        f.time = it->last_write_time(fe);
        if (indexed && f.file.native().size() > inside) {
            f.key = indexKey(crdata::utf8(std::filesystem::path(f.file.native().substr(inside))));
            const auto known = index.find(f.key);
            if (known != index.end() && known->second.size == f.size &&
                (index_shipped_ || known->second.time == indexTime(f.time))) {
                AssetInfo info{};
                info.uuid = known->second.uuid;
                info.type = static_cast<AssetType>(known->second.type);
                info.name = crdata::utf8(f.file.stem());
                info.path = f.file;
                info.source = crdata::fromUtf8(known->second.source);
                f.info = std::move(info);
            }
        }
        found.push_back(std::move(f));
    }
    std::vector<std::size_t> unknown;
    for (std::size_t i = 0; i < found.size(); ++i) {
        if (!found[i].info) unknown.push_back(i);
    }
    forEachFile(unknown.size(), [&](std::size_t i) {
        Found& f = found[unknown[i]];
        f.info = readAssetNoThrow(f.file);
    });
    index_use_ = IndexUse{found.size() - unknown.size(), unknown.size()};
    if (indexed && !index_shipped_) {
        // Solo si algo cambio (un archivo danado se intenta leer cada vez: no cuenta).
        const auto count = static_cast<std::size_t>(
            std::count_if(found.begin(), found.end(), [](const Found& f) { return f.info.has_value() && !f.key.empty(); }));
        const bool changed = count != index.size() ||
                             std::any_of(unknown.begin(), unknown.end(), [&](std::size_t i) { return found[i].info.has_value(); });
        if (changed) {
            IndexWriter out = startIndex(count);
            for (const Found& f : found) {
                if (f.info && !f.key.empty()) out.entry(f.key, indexEntry(*f.info, f.size, indexTime(f.time)));
            }
            out.save(index_file_);
        }
    }

    std::size_t duplicates = 0;
    for (Found& f : found) {
        if (!f.info) {
            continue;
        }
        std::optional<AssetInfo>& info = f.info;
        info->size_bytes = f.size;

        // Dos archivos con el mismo UUID (una copia hecha a mano en el
        // explorador): el segundo no entra, las referencias seguirian yendo
        // al primero sin avisar.
        if (by_uuid_.contains(info->uuid)) {
            ++duplicates;
            std::cerr << "[Assets] AVISO: " << crdata::utf8(f.file) << " tiene el mismo UUID que "
                      << crdata::utf8(assets_[by_uuid_[info->uuid]].path)
                      << " (copia manual?). Se ignora; reimportalo para darle uno nuevo.\n";
            continue;
        }
        stamps_[info->uuid] = f.time;
        by_uuid_.emplace(info->uuid, assets_.size());
        assets_.push_back(std::move(*info));
    }
    if (duplicates > 0) {
        std::cerr << "[Assets] " << duplicates << " assets con UUID repetido\n";
    }
}

AssetScan AssetDatabase::scanPaths(const std::filesystem::path& root, std::vector<std::filesystem::path> paths) {
    AssetScan scan;
    // Sin repetidos y sin las que ya estan dentro de otra pedida (una carpeta
    // copiada avisa de ella y de cada archivo).
    std::vector<std::pair<std::string, std::filesystem::path>> keyed;
    keyed.reserve(paths.size());
    for (std::filesystem::path& path : paths) {
        if (path.empty()) continue;
        if (path.is_relative()) path = root / path;
        keyed.emplace_back(pathKey(path), std::move(path));
    }
    std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::string last;
    for (auto& [key, path] : keyed) {
        if (!last.empty() && insideKey(key, last)) continue;
        last = key;
        scan.roots.push_back(std::move(path));
    }

    const auto add = [&](const std::filesystem::path& file, std::uintmax_t size, std::filesystem::file_time_type stamp) {
        std::optional<AssetInfo> info = readAsset(file);
        if (!info) return;
        info->size_bytes = size;
        scan.found.push_back(std::move(*info));
        scan.stamps.push_back(stamp);
    };
    for (const std::filesystem::path& path : scan.roots) {
        std::error_code error;
        const std::filesystem::file_status status = vfs::status(path, error);
        if (vfs::is_regular_file(status)) {
            add(path, vfs::file_size(path, error), vfs::last_write_time(path, error));
        } else if (vfs::is_directory(status)) {
            for (vfs::recursive_directory_iterator it(
                     path, std::filesystem::directory_options::skip_permission_denied, error), end;
                 !error && it != end; it.increment(error)) {
                if (it->is_regular_file(error)) add(it->path(), it->file_size(error), it->last_write_time(error));
            }
        }
        // (No existe: lo que habia dentro sale en applyScan.)
    }
    return scan;
}

AssetChanges AssetDatabase::applyScan(const AssetScan& scan) {
    AssetChanges changes;
    if (root_.empty() || scan.roots.empty()) return changes;
    std::vector<std::string> roots;
    roots.reserve(scan.roots.size());
    for (const std::filesystem::path& path : scan.roots) roots.push_back(pathKey(path));

    // Lo que habia dentro de las rutas pedidas: sale salvo que vuelva a aparecer.
    std::vector<std::uint8_t> stale(assets_.size(), 0);
    for (std::size_t i = 0; i < assets_.size(); ++i) {
        if (assets_[i].path.empty()) continue;  // integrado
        const std::string key = pathKey(assets_[i].path);
        for (const std::string& root : roots) {
            if (insideKey(key, root)) {
                stale[i] = 1;
                break;
            }
        }
    }

    for (std::size_t f = 0; f < scan.found.size(); ++f) {
        const AssetInfo& info = scan.found[f];
        const std::filesystem::file_time_type stamp = f < scan.stamps.size() ? scan.stamps[f] : std::filesystem::file_time_type{};
        const auto it = by_uuid_.find(info.uuid);
        if (it == by_uuid_.end()) {
            stamps_[info.uuid] = stamp;
            by_uuid_.emplace(info.uuid, assets_.size());
            assets_.push_back(info);
            stale.push_back(0);
            changes.added.push_back(info.uuid);
            continue;
        }
        const std::size_t index = it->second;
        AssetInfo& known = assets_[index];
        if (known.path.empty()) continue;  // el UUID de un integrado: no se toca
        const bool same_path = pathKey(known.path) == pathKey(info.path);
        if (!same_path) {
            // Otro archivo con su UUID: es el mismo movido si en la ruta vieja ya
            // no esta (o se pidio y no aparecio); si sigue alli, es una copia.
            std::error_code error;
            if (!stale[index] && vfs::exists(known.path, error)) {
                std::cerr << "[Assets] AVISO: " << crdata::utf8(info.path) << " tiene el mismo UUID que "
                          << crdata::utf8(known.path) << " (copia manual?). Se ignora; reimportalo para darle uno nuevo.\n";
                continue;
            }
            changes.moved.push_back(info.uuid);
        } else {
            const auto old_stamp = stamps_.find(info.uuid);
            if (old_stamp == stamps_.end() || old_stamp->second != stamp || known.type != info.type) {
                changes.modified.push_back(info.uuid);
            }
        }
        known = info;
        stamps_[info.uuid] = stamp;
        stale[index] = 0;
    }

    // Fuera lo que ya no esta (en el orden de siempre, sin huecos).
    bool any_removed = false;
    for (std::size_t i = 0; i < assets_.size(); ++i) {
        if (!stale[i]) continue;
        changes.removed.push_back(assets_[i].uuid);
        stamps_.erase(assets_[i].uuid);
        any_removed = true;
    }
    if (any_removed) {
        std::size_t write = 0;
        for (std::size_t i = 0; i < assets_.size(); ++i) {
            if (stale[i]) continue;
            if (write != i) assets_[write] = std::move(assets_[i]);
            ++write;
        }
        assets_.resize(write);
        reindex();
    }
    return changes;
}

std::optional<AssetInfo> AssetDatabase::find(const Uuid& uuid) const {
    const auto it = by_uuid_.find(uuid);
    if (it == by_uuid_.end()) {
        return std::nullopt;
    }
    return assets_[it->second];
}

std::vector<AssetInfo> AssetDatabase::inFolder(const std::filesystem::path& folder) const {
    std::vector<AssetInfo> result;
    std::error_code error;
    const std::filesystem::path wanted = std::filesystem::weakly_canonical(folder, error);
    for (const AssetInfo& info : assets_) {
        if (info.path.empty()) {
            continue;
        }
        if (std::filesystem::weakly_canonical(info.path.parent_path(), error) == wanted) {
            result.push_back(info);
        }
    }
    std::sort(result.begin(), result.end(),
              [](const AssetInfo& a, const AssetInfo& b) { return lower(a.name) < lower(b.name); });
    return result;
}

bool AssetDatabase::move(const Uuid& uuid, const std::filesystem::path& new_path) {
    const auto it = by_uuid_.find(uuid);
    if (it == by_uuid_.end() || assets_[it->second].path.empty()) {
        return false;  // no existe o es integrado
    }
    AssetInfo& info = assets_[it->second];
    std::error_code error;
    if (vfs::exists(new_path, error)) {
        std::cerr << "[Assets] Ya existe " << crdata::utf8(new_path) << "\n";
        return false;
    }
    std::filesystem::create_directories(new_path.parent_path(), error);
    std::filesystem::rename(info.path, new_path, error);
    if (error) {
        std::cerr << "[Assets] No se pudo mover " << crdata::utf8(info.path) << ": "
                  << error.message() << "\n";
        return false;
    }
    info.path = new_path;
    info.name = crdata::utf8(new_path.stem());
    return true;
}

bool AssetDatabase::remove(const Uuid& uuid) {
    const auto it = by_uuid_.find(uuid);
    if (it == by_uuid_.end() || assets_[it->second].path.empty()) {
        return false;
    }
    std::error_code error;
    std::filesystem::remove(assets_[it->second].path, error);
    if (error) {
        std::cerr << "[Assets] No se pudo borrar " << crdata::utf8(assets_[it->second].path)
                  << ": " << error.message() << "\n";
        return false;
    }
    refresh();
    return true;
}

}  // namespace cramion::assets
