#include "CramionCore/asset/AssetDependencies.h"

#include "CramionCore/asset/AssetDatabase.h"

#include "CrData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

namespace cramion::assets {

namespace {

// Versiones unicas entre todos los grafos (el editor cambia uno por otro
// construido de cero y compara versiones para saber si algo cambio).
std::uint64_t nextVersion() {
    static std::atomic<std::uint64_t> counter{0};
    return ++counter;
}

// Formato de la cache (Library/AssetDependencies.json). Subir la version si
// cambia lo que se saca de cada archivo: la vieja se ignora y se lee todo.
// (2: se leen los .crclipmeta y la clave "textures" es una carpeta.)
constexpr const char* kCacheFormat = "cramion-asset-dependencies";
constexpr int kCacheVersion = 2;

// Un texto mas grande no se lee entero por sus referencias (una escena de un
// mundo enorme): se queda como hoja y se avisa.
constexpr std::uint64_t kMaxTextBytes = 256ull * 1024 * 1024;

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

std::filesystem::path fromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// Clave de una ruta relativa para comparar: '/' y, en Windows, minusculas (el
// sistema de archivos no las distingue).
std::string keyOf(std::string relative) {
    std::replace(relative.begin(), relative.end(), '\\', '/');
#if defined(_WIN32)
    relative = lower(std::move(relative));
#endif
    while (!relative.empty() && relative.back() == '/') relative.pop_back();
    return relative;
}

std::string extensionOf(const std::string& relative) {
    const std::size_t slash = relative.find_last_of('/');
    const std::size_t dot = relative.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || dot + 1 == relative.size()) return {};
    return lower(relative.substr(dot));
}

std::string folderOf(const std::string& relative) {
    const std::size_t slash = relative.find_last_of('/');
    return slash == std::string::npos ? std::string() : relative.substr(0, slash);
}

std::string filenameOf(const std::string& relative) {
    const std::size_t slash = relative.find_last_of('/');
    return slash == std::string::npos ? relative : relative.substr(slash + 1);
}

std::string stemOf(const std::string& relative) {
    const std::string name = filenameOf(relative);
    const std::size_t dot = name.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}

bool startsWith(const std::string& text, const std::string& prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

// `key` es `folder` o esta dentro (las dos con keyOf).
bool insideKey(const std::string& key, const std::string& folder) {
    if (folder.empty()) return true;
    return key == folder || (key.size() > folder.size() && key.compare(0, folder.size(), folder) == 0 && key[folder.size()] == '/');
}

// --- Que se lee de cada archivo -------------------------------------------------

// JSON del motor y otros textos con rutas o UUID (los de PathReferences y los
// de DataPack::collectDependencies).
bool isJsonText(const std::string& extension) {
    static const std::unordered_set<std::string> kJson = {
        ".crscene",  ".crprefab", ".crmat",   ".cranimator", ".crvfx",   ".crdialog",       ".crfsm",
        ".crbt",     ".crmmdb",   ".crrt",    ".crgraph",    ".crshadergraph", ".crtileset", ".crui",
        ".crsprite", ".crpreset", ".crcontroller", ".crcell", ".json",   ".crmask",         ".crpaint",
        ".crtimeline", ".crspline", ".crlocale", ".crinput",
        // Eventos de los clips de un modelo (<modelo>.crdata.crclipmeta): sus
        // parametros pueden nombrar assets, como la cabecera de un .cranim.
        ".crclipmeta",
    };
    return kJson.contains(extension);
}

bool isCode(const std::string& extension) {
    return extension == ".cpp" || extension == ".h" || extension == ".hpp" || extension == ".cc" ||
           extension == ".cxx" || extension == ".inl";
}

// Otros textos: shaders (sus #include), tablas y notas (se leen igual que un JSON).
bool isOtherText(const std::string& extension) {
    return extension == ".crshader" || extension == ".glsl" || extension == ".csv" || extension == ".txt" ||
           extension == ".ini";
}

// Solo la primera linea es una cabecera JSON (el resto, binario o pistas).
bool isFirstLineJson(const std::string& extension) { return extension == ".cranim" || extension == ".crfracture"; }

// Extensiones de archivo de Assets: un literal que acaba asi es una ruta y,
// si no existe, una referencia rota.
bool isKnownAssetExtension(const std::string& extension) {
    static const std::unordered_set<std::string> kKnown = {
        // imagenes
        ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".psd", ".tif", ".tiff", ".dds", ".hdr", ".exr", ".gif", ".ktx2",
        // audio y video
        ".wav", ".ogg", ".mp3", ".flac", ".mp4", ".webm", ".mov", ".mkv", ".avi", ".m4v",
        // motor
        ".crdata", ".crscene", ".crprefab", ".crmat", ".cranimator", ".cranim", ".crvfx", ".crdialog", ".crfsm",
        ".crbt", ".crmmdb", ".crrt", ".crgraph", ".crshader", ".crshadergraph", ".crterrain", ".crtileset", ".crui",
        ".crsprite", ".crmask", ".crfracture", ".crbake", ".crrefl", ".crnav", ".crcell", ".crpreset",
        ".crcontroller", ".crtimeline",
        // fuentes, datos y codigo
        ".ttf", ".otf", ".csv", ".cpp", ".h", ".hpp", ".glsl", ".json",
        // modelos sin importar
        ".fbx", ".obj", ".gltf", ".glb", ".dae", ".blend",
    };
    return kKnown.contains(extension);
}

bool isHex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

// UUIDs (8-4-4-4-12) que aparecen en un texto.
void findUuids(const std::string& text, std::vector<std::string>& out) {
    const std::size_t n = text.size();
    for (std::size_t i = 0; i + 36 <= n; ++i) {
        if (!isHex(text[i]) || (i > 0 && (isHex(text[i - 1]) || text[i - 1] == '-'))) continue;
        bool ok = true;
        for (std::size_t k = 0; k < 36 && ok; ++k) {
            const char c = text[i + k];
            ok = (k == 8 || k == 13 || k == 18 || k == 23) ? c == '-' : isHex(c);
        }
        if (ok && (i + 36 == n || (!isHex(text[i + 36]) && text[i + 36] != '-'))) {
            out.push_back(lower(text.substr(i, 36)));
            i += 35;
        }
    }
}

// Claves de JSON cuyo valor es un nombre o un texto, nunca una referencia
// ("name": "Enemigo" no es el prefab Enemigo).
bool ignoredKey(const std::string& key) {
    static const std::unordered_set<std::string> kIgnored = {
        "name", "nombre", "tag", "tags", "layer", "label", "title", "titulo", "text", "texto",
        "tooltip", "description", "descripcion", "comment", "class", "type",
    };
    return kIgnored.contains(lower(key));
}

// Claves cuyo valor es una carpeta de Assets ("textures": la carpeta de las
// texturas de los bloques de un VoxelWorld, que el juego lee entera).
bool folderKey(const std::string& key) {
    const std::string k = lower(key);
    return k.find("folder") != std::string::npos || k.find("carpeta") != std::string::npos ||
           k.find("directory") != std::string::npos || k == "dir" || k == "textures";
}

// Textos entre comillas dobles (de una linea). `json`: lo que va seguido de
// ':' es una clave, no un valor, y los valores de algunas claves (ignoredKey)
// no cuentan.
void findQuoted(const std::string& text, bool json, std::vector<std::string>& out) {
    const std::size_t n = text.size();
    std::string value;
    std::string last_key;
    for (std::size_t i = 0; i < n; ++i) {
        if (text[i] != '"') continue;
        std::size_t j = i + 1;
        value.clear();
        bool too_long = false;
        while (j < n && text[j] != '"' && text[j] != '\n') {
            if (text[j] == '\\' && j + 1 < n) {
                // "Audio\\golpe.wav" (JSON o C++): la barra escapada es un separador.
                value += text[j + 1] == '\\' ? '/' : text[j + 1];
                j += 2;
                continue;
            }
            if (value.size() < 512) value += text[j];
            else too_long = true;
            ++j;
        }
        if (j >= n || text[j] != '"') {  // sin cerrar en la linea: el siguiente texto
            i = j;
            continue;
        }
        bool key = false;
        if (json) {
            std::size_t k = j + 1;
            while (k < n && (text[k] == ' ' || text[k] == '\t' || text[k] == '\r' || text[k] == '\n')) ++k;
            key = k < n && text[k] == ':';
            if (key) last_key = value;
        }
        if (!key && !too_long && value.size() >= 2 && !(json && ignoredKey(last_key))) {
            // El valor de una clave de carpeta ("folder": "Mundo") es una carpeta
            // aunque no lleve '/' (como la de las teselas de un TerrainGrid).
            if (json && value.back() != '/' && extensionOf(value).empty() && folderKey(last_key)) value += '/';
            out.push_back(value);
        }
        i = j;
    }
}

// Un literal como ruta candidata relativa a Assets ('/', sin "Assets/" ni
// "./"). Vacia si no puede ser una ruta de dentro de Assets. Una '/' al
// final se queda: dice que es una carpeta ("Niveles/").
std::string candidatePath(std::string value) {
    if (value.size() < 2 || value.size() > 260) return {};
    for (const char c : value) {
        if (static_cast<unsigned char>(c) < 0x20 || c == '"' || c == '<' || c == '>' || c == '|' || c == '*' || c == '?') {
            return {};
        }
    }
    std::replace(value.begin(), value.end(), '\\', '/');
    while (startsWith(value, "./")) value.erase(0, 2);
    if (startsWith(value, "Assets/") || startsWith(value, "assets/")) value.erase(0, 7);
    const bool folder = !value.empty() && value.back() == '/';
    while (!value.empty() && value.back() == '/') value.pop_back();
    if (value.empty() || value.front() == '/' || value.find(':') != std::string::npos || value.find("//") != std::string::npos) {
        return {};
    }
    if (folder) value += '/';
    return value;
}

std::uint64_t fnv1a(const std::string& text) {
    std::uint64_t h = 1469598103934665603ull;
    for (const char c : text) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    return h;
}

bool readFile(const std::filesystem::path& file, std::string& out, std::uint64_t limit) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0 || static_cast<std::uint64_t>(size) > limit) return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(size));
    if (size > 0) in.read(out.data(), size);
    return static_cast<bool>(in) || in.eof();
}

// Las referencias de un texto (JSON, codigo o shader), sin repetidos.
void textReferences(const std::string& text, bool json, bool code, std::vector<RawReference>& refs) {
    std::vector<std::string> found;
    findUuids(text, found);
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    for (std::string& id : found) refs.push_back(RawReference{DependencyKind::Uuid, std::move(id)});

    found.clear();
    findQuoted(text, json, found);
    std::vector<std::string> paths;
    paths.reserve(found.size());
    for (std::string& value : found) {
        std::string candidate = candidatePath(std::move(value));
        if (candidate.empty() || Uuid::parse(candidate).valid()) continue;
        // Solo lo que puede ser una ruta o un nombre de escena/prefab: con '/'
        // o con extension, o un nombre corto sin espacios raros (Scene.load("Nivel2")).
        if (candidate.find('/') == std::string::npos && extensionOf(candidate).empty() &&
            (candidate.size() > 64 || candidate.find_first_of("{}%$") != std::string::npos)) {
            continue;
        }
        paths.push_back(std::move(candidate));
    }
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    const DependencyKind kind = code ? DependencyKind::Code : DependencyKind::Path;
    for (std::string& p : paths) refs.push_back(RawReference{kind, std::move(p)});
}

// Lee un archivo de Assets y saca sus referencias (cualquier hilo).
DependencyFileScan scanFile(const std::filesystem::path& file, std::string relative, std::uint64_t size,
                            std::int64_t stamp) {
    DependencyFileScan scan;
    scan.path = std::move(relative);
    scan.size = size;
    scan.stamp = stamp;
    const std::string extension = extensionOf(scan.path);
    const bool json = isJsonText(extension);
    const bool code = isCode(extension);
    if (json || code || isOtherText(extension)) {
        std::string text;
        if (size > kMaxTextBytes || !readFile(file, text, kMaxTextBytes)) {
            if (size > kMaxTextBytes) {
                std::cerr << "[Dependencias] " << scan.path << " es demasiado grande para buscar sus referencias ("
                          << (size >> 20) << " MB)\n";
            }
            return scan;
        }
        scan.scanned = true;
        scan.hash = fnv1a(text);
        textReferences(text, json, code, scan.refs);
    } else if (isFirstLineJson(extension)) {
        std::ifstream in(file, std::ios::binary);
        std::string line;
        if (in && std::getline(in, line) && line.size() < (16u << 20)) {
            scan.scanned = true;
            textReferences(line, /*json=*/true, /*code=*/false, scan.refs);
        }
    } else if (extension == crdata::kExtension) {
        // Cabecera: el original (para reimportar) y los ajustes de importacion.
        // Las texturas van incrustadas (Importer: embedTextures).
        if (const std::optional<crdata::Header> header = crdata::readHeader(file)) {
            scan.scanned = true;
            if (!header->source.empty()) scan.refs.push_back(RawReference{DependencyKind::Source, header->source});
            if (!header->settings_json.empty()) textReferences(header->settings_json, true, false, scan.refs);
        }
    }
    // Su propio UUID no es una dependencia (lo quita resolve(), que lo sabe).
    return scan;
}

bool skippedFile(const std::string& relative) {
    // Temporales de escrituras atomicas (se renombran enseguida).
    const std::string name = lower(filenameOf(relative));
    const auto ends = [&](const char* suffix) {
        const std::size_t n = std::strlen(suffix);
        return name.size() >= n && name.compare(name.size() - n, n, suffix) == 0;
    };
    return ends(".tmp") || ends(".tmp-rename") || ends(".reimport") || name == "thumbs.db" || name == ".ds_store";
}

// Lee en paralelo (miles de prefabs: el disco y la busqueda mandan).
void scanInParallel(std::vector<std::pair<std::filesystem::path, DependencyFileScan*>>& work) {
    if (work.empty()) return;
    std::atomic<std::size_t> next{0};
    const auto run = [&]() {
        for (std::size_t i = next.fetch_add(1); i < work.size(); i = next.fetch_add(1)) {
            DependencyFileScan& target = *work[i].second;
            // Una excepcion en un hilo de estos cerraria el editor
            // (std::terminate) y en este dejaria los otros sin esperar: el
            // archivo se queda como hoja sin leer (sin memoria, un nombre que
            // no se puede convertir...) y se sigue con los demas.
            try {
                target = scanFile(work[i].first, target.path, target.size, target.stamp);
            } catch (...) {
                target.scanned = false;
                target.hash = 0;
                target.refs.clear();
            }
        }
    };
    // Pocos hilos: es sobre todo disco y el editor sigue trabajando mientras.
    const std::size_t workers =
        std::min<std::size_t>(std::max(1u, std::thread::hardware_concurrency() / 4), std::min<std::size_t>(4, work.size()));
    std::vector<std::thread> threads;
    try {
        for (std::size_t t = 1; t < workers; ++t) threads.emplace_back(run);
    } catch (const std::exception&) {
        // Sin hilos: lo que falte lo hace este.
    }
    run();
    for (std::thread& t : threads) t.join();
}

// Relativa a `root` con '/' (vacia si esta fuera).
std::string relativeTo(const std::filesystem::path& root, const std::filesystem::path& path) {
    if (path.empty()) return {};
    const std::filesystem::path absolute = path.is_relative() ? root / path : path;
    const std::filesystem::path rel = absolute.lexically_normal().lexically_relative(root.lexically_normal());
    if (rel.empty()) return {};
    const std::string text = utf8(rel);
    if (text == "." ) return {};
    if (text == ".." || startsWith(text, "../")) return {};
    return text;
}

// Prioridad al juntar dos aristas al mismo archivo: la mas fuerte se queda.
int strength(DependencyKind kind) {
    switch (kind) {
        case DependencyKind::Uuid: return 7;
        case DependencyKind::Path: return 6;
        case DependencyKind::Companion: return 5;
        case DependencyKind::Folder: return 4;
        case DependencyKind::Code: return 3;
        case DependencyKind::Name: return 2;
        case DependencyKind::Source: return 1;
    }
    return 0;
}

}  // namespace

const char* dependencyKindName(DependencyKind kind) {
    switch (kind) {
        case DependencyKind::Uuid: return "uuid";
        case DependencyKind::Path: return "ruta";
        case DependencyKind::Name: return "nombre";
        case DependencyKind::Folder: return "carpeta";
        case DependencyKind::Companion: return "hermano";
        case DependencyKind::Code: return "codigo";
        case DependencyKind::Source: return "original";
    }
    return "?";
}

AssetUuidList assetUuidList(const AssetDatabase& database) {
    AssetUuidList list;
    list.reserve(database.all().size());
    for (const AssetInfo& info : database.all()) {
        if (!info.path.empty()) list.emplace_back(info.uuid, info.path);
    }
    return list;
}

// --- Construir -----------------------------------------------------------------

void AssetDependencyGraph::clear() {
    root_.clear();
    nodes_.clear();
    raw_.clear();
    keys_.clear();
    by_key_.clear();
    by_uuid_.clear();
    inverse_.clear();
    folders_.clear();
    data_folders_.clear();
    by_stem_.clear();
    since_cache_ = {};
    stats_ = {};
    dirty_ = false;
    version_ = nextVersion();
}

void AssetDependencyGraph::build(const std::filesystem::path& assets_root, const AssetDatabase& database,
                                 const std::filesystem::path& cache_file) {
    build(assets_root, assetUuidList(database), cache_file);
}

void AssetDependencyGraph::build(const std::filesystem::path& assets_root, const AssetUuidList& uuids,
                                 const std::filesystem::path& cache_file) {
    const auto start = std::chrono::steady_clock::now();
    clear();
    root_ = assets_root.lexically_normal();

    // Lo que habia la ultima vez (clave -> archivo leido). Una cache rara (un
    // campo de otro tipo: value() lanza) se ignora entera: se lee todo.
    std::unordered_map<std::string, DependencyFileScan> cached;
    bool have_cache = false;
    if (!cache_file.empty()) {
        try {
            std::string text;
            if (readFile(cache_file, text, 1ull << 31)) {
                const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
                if (json.is_object() && json.value("format", std::string()) == kCacheFormat &&
                    json.value("version", 0) == kCacheVersion && json.contains("files") && json["files"].is_array()) {
                    have_cache = true;
                    for (const nlohmann::json& f : json["files"]) {
                        if (!f.is_object() || !f.contains("p") || !f["p"].is_string()) continue;
                        DependencyFileScan scan;
                        scan.path = f["p"].get<std::string>();
                        scan.size = f.value("s", std::uint64_t{0});
                        scan.stamp = f.value("t", std::int64_t{0});
                        scan.hash = f.value("h", std::uint64_t{0});
                        scan.scanned = f.value("r", false);
                        // Los UUID en un solo texto separados por espacios (una escena
                        // nombra el de cada entidad: miles; asi la cache pesa poco).
                        if (f.contains("u") && f["u"].is_string()) {
                            const std::string& list = f["u"].get_ref<const std::string&>();
                            for (std::size_t start = 0; start < list.size();) {
                                std::size_t stop = list.find(' ', start);
                                if (stop == std::string::npos) stop = list.size();
                                if (stop > start) scan.refs.push_back(RawReference{DependencyKind::Uuid, list.substr(start, stop - start)});
                                start = stop + 1;
                            }
                        }
                        if (f.contains("d") && f["d"].is_array()) {
                            for (const nlohmann::json& d : f["d"]) {
                                if (!d.is_array() || d.size() != 2 || !d[0].is_number_integer() || !d[1].is_string()) continue;
                                const int kind = d[0].get<int>();
                                if (kind < 0 || kind > static_cast<int>(DependencyKind::Source)) continue;
                                scan.refs.push_back(RawReference{static_cast<DependencyKind>(kind), d[1].get<std::string>()});
                            }
                        }
                        std::string key = keyOf(scan.path);
                        cached.emplace(std::move(key), std::move(scan));
                    }
                }
            }
        } catch (const std::exception&) {
            cached.clear();
            have_cache = false;
        }
    }

    // Todos los archivos de Assets/ (fecha y tamano; el contenido solo si cambio).
    std::vector<DependencyFileScan> files;
    std::vector<std::pair<std::filesystem::path, DependencyFileScan*>> work;
    std::vector<std::filesystem::path> absolute;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator it(root_, std::filesystem::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        std::error_code fe;
        if (!it->is_regular_file(fe)) continue;
        std::string relative = relativeTo(root_, it->path());
        if (relative.empty() || skippedFile(relative)) continue;
        DependencyFileScan scan;
        scan.path = std::move(relative);
        scan.size = it->file_size(fe);
        scan.stamp = static_cast<std::int64_t>(it->last_write_time(fe).time_since_epoch().count());
        files.push_back(std::move(scan));
        absolute.push_back(it->path());
    }

    std::vector<std::uint8_t> was_cached(files.size(), 0);
    for (std::size_t i = 0; i < files.size(); ++i) {
        const std::string key = keyOf(files[i].path);
        const auto it = cached.find(key);
        if (it != cached.end() && it->second.size == files[i].size && it->second.stamp == files[i].stamp) {
            DependencyFileScan& old = it->second;
            files[i].hash = old.hash;
            files[i].scanned = old.scanned;
            files[i].refs = std::move(old.refs);
            was_cached[i] = 1;
            cached.erase(it);
            ++stats_.cached;
        }
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (!was_cached[i]) work.emplace_back(absolute[i], &files[i]);
    }
    scanInParallel(work);
    stats_.read = work.size();

    // Lo que cambio desde la cache (el editor cerrado). Un archivo con otra
    // fecha pero el mismo contenido (se guardo sin cambios) no cuenta.
    if (have_cache) {
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (was_cached[i]) continue;
            const auto it = cached.find(keyOf(files[i].path));
            if (it == cached.end()) {
                since_cache_.added.push_back(files[i].path);
                continue;
            }
            const bool same_content = it->second.hash != 0 && it->second.hash == files[i].hash && it->second.size == files[i].size;
            if (!same_content) since_cache_.modified.push_back(files[i].path);
            cached.erase(it);
        }
        for (auto& [key, scan] : cached) since_cache_.removed.push_back(scan.path);
        std::sort(since_cache_.added.begin(), since_cache_.added.end());
        std::sort(since_cache_.modified.begin(), since_cache_.modified.end());
        std::sort(since_cache_.removed.begin(), since_cache_.removed.end());
    }

    setNodes(std::move(files));
    resolve(uuids);
    dirty_ = !have_cache || stats_.read > 0 || !since_cache_.removed.empty();
    stats_.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void AssetDependencyGraph::setNodes(std::vector<DependencyFileScan> files) {
    std::vector<std::pair<std::string, std::size_t>> order;
    order.reserve(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) order.emplace_back(keyOf(files[i].path), i);
    std::sort(order.begin(), order.end());
    // Sin repetidos (la misma ruta pedida dos veces).
    order.erase(std::unique(order.begin(), order.end(),
                            [](const auto& a, const auto& b) { return a.first == b.first; }),
                order.end());
    nodes_.clear();
    raw_.clear();
    keys_.clear();
    nodes_.reserve(order.size());
    raw_.reserve(order.size());
    keys_.reserve(order.size());
    for (auto& [key, index] : order) {
        DependencyFileScan& f = files[index];
        AssetNode node;
        node.path = std::move(f.path);
        node.size = f.size;
        node.stamp = f.stamp;
        node.hash = f.hash;
        node.scanned = f.scanned;
        nodes_.push_back(std::move(node));
        raw_.push_back(std::move(f.refs));
        keys_.push_back(std::move(key));
    }
}

std::size_t AssetDependencyGraph::find(const std::string& key) const {
    const auto it = by_key_.find(key);
    return it == by_key_.end() ? kNoNode : it->second;
}

void AssetDependencyGraph::addEdge(Edges& edges, std::size_t self, std::size_t to, DependencyKind kind) const {
    if (to == kNoNode || to == self) return;
    const auto [it, inserted] = edges.emplace(to, kind);
    if (!inserted && strength(kind) > strength(it->second)) it->second = kind;
}

void AssetDependencyGraph::addFolderEdges(Edges& edges, std::size_t self, const std::string& folder_key,
                                          DependencyKind kind) const {
    // Claves ordenadas: lo de dentro de una carpeta es un rango.
    const std::string prefix = folder_key + "/";
    for (auto it = std::lower_bound(keys_.begin(), keys_.end(), prefix); it != keys_.end() && startsWith(*it, prefix); ++it) {
        addEdge(edges, self, static_cast<std::size_t>(it - keys_.begin()), kind);
    }
}

// Una ruta candidata: archivo, carpeta, escena/prefab sin extension o por nombre.
bool AssetDependencyGraph::resolveCandidate(Edges& edges, std::size_t self, const std::string& candidate,
                                            DependencyKind kind) const {
    if (candidate.find("..") != std::string::npos) return false;
    const bool folder_hint = !candidate.empty() && candidate.back() == '/';
    const std::string key = keyOf(candidate);
    if (key.empty()) return false;
    if (!folder_hint) {
        if (const std::size_t index = find(key); index != kNoNode) {
            addEdge(edges, self, index, kind);
            return true;
        }
    }
    // Una carpeta: con '/' dentro o al final, o con datos de mundo (TerrainGrid.folder).
    bool found = false;
    if (folders_.contains(key) && (folder_hint || key.find('/') != std::string::npos || data_folders_.contains(key))) {
        addFolderEdges(edges, self, key, DependencyKind::Folder);
        found = true;
    }
    if (!folder_hint && extensionOf(key).empty()) {
        // Escena, prefab o dialogo sin extension (Scene.load("Niveles/Bosque"),
        // Dialogue.start("Dialogos/Mercader")), tambien si al lado hay una
        // carpeta que se llama igual (Prefabs/Enemigo.crprefab y Prefabs/Enemigo/
        // con sus texturas: el juego carga el prefab, no la carpeta).
        for (const char* extension : {".crscene", ".crprefab", ".crdialog"}) {
            if (const std::size_t index = find(key + extension); index != kNoNode) {
                addEdge(edges, self, index, kind);
                found = true;
            }
        }
        if (found) return true;
        // Por nombre en todo el proyecto (Scene.load("Nivel2"), Dialogue.start("Mercader")).
        if (const auto it = by_stem_.find(lower(filenameOf(key))); it != by_stem_.end()) {
            for (const std::size_t index : it->second) addEdge(edges, self, index, DependencyKind::Name);
            return true;
        }
    }
    return found;
}

void AssetDependencyGraph::resolveReference(Edges& edges, std::size_t self, const std::string& folder,
                                            const RawReference& ref, std::vector<std::string>* missing) const {
    // Relativa a Assets o, si no esta, a la carpeta del archivo (#include "Comun.h",
    // la imagen de un tileset junto a el).
    const auto here = [&](const std::string& text, DependencyKind kind) -> bool {
        if (resolveCandidate(edges, self, text, kind)) return true;
        if (folder.empty() || text.empty()) return false;
        // (nada de "near": windows.h lo define como macro)
        std::string beside = utf8(fromUtf8(folder + "/" + text).lexically_normal());
        if (!text.empty() && text.back() == '/' && (beside.empty() || beside.back() != '/')) beside += '/';
        if (beside.empty() || startsWith(beside, "..")) return false;
        return resolveCandidate(edges, self, beside, kind);
    };
    switch (ref.kind) {
        case DependencyKind::Uuid: {
            const Uuid uuid = Uuid::parse(ref.text);
            if (const auto it = by_uuid_.find(uuid); it != by_uuid_.end()) addEdge(edges, self, it->second, DependencyKind::Uuid);
            break;
        }
        case DependencyKind::Path:
        case DependencyKind::Code: {
            const bool found = here(ref.text, ref.kind);
            // Rota: una ruta de asset que no esta (en el codigo no las cabeceras:
            // las del SDK o del sistema tambien van entre comillas).
            const std::string extension = extensionOf(ref.text);
            if (!found && missing != nullptr && isKnownAssetExtension(extension) &&
                !(ref.kind == DependencyKind::Code && isCode(extension)) &&
                ref.text.find_first_of("%{}") == std::string::npos && ref.text.find("..") == std::string::npos) {
                missing->push_back(ref.text);
            }
            break;
        }
        case DependencyKind::Source: {
            const std::string relative = relativeTo(root_, fromUtf8(ref.text));
            if (!relative.empty()) addEdge(edges, self, find(keyOf(relative)), DependencyKind::Source);
            break;
        }
        default: break;
    }
}

void AssetDependencyGraph::resolve(const AssetUuidList& uuids) {
    by_key_.clear();
    by_uuid_.clear();
    folders_.clear();
    data_folders_.clear();
    by_stem_.clear();
    by_key_.reserve(keys_.size());
    for (std::size_t i = 0; i < keys_.size(); ++i) {
        by_key_.emplace(keys_[i], i);
        // Todas las carpetas que lo contienen.
        for (std::size_t slash = keys_[i].find('/'); slash != std::string::npos; slash = keys_[i].find('/', slash + 1)) {
            folders_.insert(keys_[i].substr(0, slash));
        }
        const std::string extension = extensionOf(keys_[i]);
        // Lo que el juego busca por nombre: escenas, prefabs y dialogos (findDialogue).
        if (extension == ".crscene" || extension == ".crprefab" || extension == ".crdialog") {
            by_stem_[lower(stemOf(keys_[i]))].push_back(i);
        }
        // Las carpetas con datos de mundo (teselas de terreno, celdas): un nombre
        // suelto de una carpeta asi tambien es una referencia (TerrainGrid.folder).
        if (extension == ".crterrain" || extension == ".crcell") data_folders_.insert(folderOf(keys_[i]));
        nodes_[i].uuid = {};
        nodes_[i].dependencies.clear();
        nodes_[i].missing.clear();
    }
    for (const auto& [uuid, path] : uuids) {
        const std::size_t index = find(keyOf(relativeTo(root_, path)));
        if (index == kNoNode || !uuid.valid()) continue;
        nodes_[index].uuid = uuid;
        by_uuid_.emplace(uuid, index);
    }

    inverse_.assign(nodes_.size(), {});
    stats_.edges = 0;
    stats_.missing = 0;
    Edges edges;  // destino -> la mas fuerte
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        edges.clear();
        const std::string& key = keys_[i];
        const std::string folder = folderOf(nodes_[i].path);
        std::vector<std::string> missing;
        for (const RawReference& ref : raw_[i]) resolveReference(edges, i, folder, ref, &missing);

        // Hermanos por convencion. <archivo>.<algo> en la misma carpeta
        // (.meta, .crclipmeta de los modelos, .crsprite de las imagenes):
        // claves seguidas.
        {
            const std::string prefix = key + ".";
            for (auto it = std::lower_bound(keys_.begin(), keys_.end(), prefix); it != keys_.end() && startsWith(*it, prefix); ++it) {
                if (it->find('/', prefix.size()) == std::string::npos) {
                    addEdge(edges, i, static_cast<std::size_t>(it - keys_.begin()), DependencyKind::Companion);
                }
            }
        }
        const std::string extension = extensionOf(key);
        const std::string key_folder = folderOf(key);
        const std::string base = key_folder.empty() ? stemOf(key) : key_folder + "/" + stemOf(key);
        if (extension == ".crscene") {
            // Iluminacion horneada, sondas de reflejos, navmesh horneada y las
            // celdas externas de World Partition (<escena>.cells/).
            for (const char* companion : {".crbake", ".crrefl", ".crnav"}) {
                addEdge(edges, i, find(base + companion), DependencyKind::Companion);
            }
            if (folders_.contains(base + ".cells")) addFolderEdges(edges, i, base + ".cells", DependencyKind::Companion);
        } else if (extension == ".crprefab") {
            addEdge(edges, i, find(base + ".crgraph"), DependencyKind::Companion);  // el Event Graph de un Blueprint
        }

        AssetNode& node = nodes_[i];
        node.dependencies.reserve(edges.size());
        for (const auto& [to, kind] : edges) {
            node.dependencies.push_back(AssetDependency{nodes_[to].path, kind});
            inverse_[to].emplace_back(i, kind);
        }
        std::sort(node.dependencies.begin(), node.dependencies.end(),
                  [](const AssetDependency& a, const AssetDependency& b) { return a.path < b.path; });
        std::sort(missing.begin(), missing.end());
        missing.erase(std::unique(missing.begin(), missing.end()), missing.end());
        node.missing = std::move(missing);
        stats_.edges += node.dependencies.size();
        stats_.missing += node.missing.size();
    }
    stats_.files = nodes_.size();
    version_ = nextVersion();
}

std::vector<AssetDependency> AssetDependencyGraph::resolveText(const std::string& text, bool code,
                                                               std::vector<std::string>* missing) const {
    std::vector<RawReference> refs;
    textReferences(text, /*json=*/!code, code, refs);
    Edges edges;
    for (const RawReference& ref : refs) resolveReference(edges, kNoNode, std::string(), ref, missing);
    std::vector<AssetDependency> out;
    out.reserve(edges.size());
    for (const auto& [to, kind] : edges) out.push_back(AssetDependency{nodes_[to].path, kind});
    std::sort(out.begin(), out.end(), [](const AssetDependency& a, const AssetDependency& b) { return a.path < b.path; });
    if (missing != nullptr) {
        std::sort(missing->begin(), missing->end());
        missing->erase(std::unique(missing->begin(), missing->end()), missing->end());
    }
    return out;
}

// --- Incremental ---------------------------------------------------------------

DependencyPathScan AssetDependencyGraph::scanPaths(const std::filesystem::path& assets_root,
                                                   const std::vector<std::filesystem::path>& paths) {
    DependencyPathScan scan;
    const std::filesystem::path root = assets_root.lexically_normal();
    // Sin repetidos y sin las que ya estan dentro de otra pedida.
    std::vector<std::pair<std::string, std::string>> keyed;  // clave, relativa
    for (const std::filesystem::path& path : paths) {
        if (path.empty()) continue;
        std::string relative = relativeTo(root, path);
        const std::filesystem::path absolute = path.is_relative() ? root / path : path;
        if (relative.empty() && absolute.lexically_normal() != root) continue;  // fuera de Assets
        keyed.emplace_back(keyOf(relative), std::move(relative));
    }
    std::sort(keyed.begin(), keyed.end());
    std::vector<std::pair<std::string, std::string>> roots;
    for (auto& entry : keyed) {
        if (!roots.empty() && insideKey(entry.first, roots.back().first)) continue;
        roots.push_back(std::move(entry));
    }
    std::vector<std::pair<std::filesystem::path, DependencyFileScan*>> work;
    std::vector<std::filesystem::path> absolute;
    for (const auto& [key, relative] : roots) {
        scan.roots.push_back(relative);
        const std::filesystem::path path = relative.empty() ? root : root / fromUtf8(relative);
        std::error_code error;
        const std::filesystem::file_status status = std::filesystem::status(path, error);
        const auto add = [&](const std::filesystem::path& file, std::string rel) {
            if (rel.empty() || skippedFile(rel)) return;
            std::error_code fe;
            DependencyFileScan f;
            f.path = std::move(rel);
            f.size = std::filesystem::file_size(file, fe);
            f.stamp = static_cast<std::int64_t>(std::filesystem::last_write_time(file, fe).time_since_epoch().count());
            scan.files.push_back(std::move(f));
            absolute.push_back(file);
        };
        if (std::filesystem::is_regular_file(status)) {
            add(path, relative);
        } else if (std::filesystem::is_directory(status)) {
            for (std::filesystem::recursive_directory_iterator it(path, std::filesystem::directory_options::skip_permission_denied, error), end;
                 !error && it != end; it.increment(error)) {
                std::error_code fe;
                if (it->is_regular_file(fe)) add(it->path(), relativeTo(root, it->path()));
            }
        }
        // (No existe: lo que habia dentro sale al aplicarlo.)
    }
    work.reserve(scan.files.size());
    for (std::size_t i = 0; i < scan.files.size(); ++i) work.emplace_back(absolute[i], &scan.files[i]);
    scanInParallel(work);
    return scan;
}

DependencyChanges AssetDependencyGraph::apply(const DependencyPathScan& scan, const AssetDatabase& database) {
    return apply(scan, assetUuidList(database));
}

DependencyChanges AssetDependencyGraph::apply(const DependencyPathScan& scan, const AssetUuidList& uuids) {
    DependencyChanges changes;
    if (root_.empty()) return changes;
    // Las rutas pedidas, para mirar si un archivo esta dentro por sus carpetas
    // (no comparando cada archivo con cada ruta: tras un "git pull" con el
    // editor abierto pueden ser miles de archivos y miles de rutas).
    std::unordered_set<std::string> roots;
    roots.reserve(scan.roots.size());
    for (const std::string& r : scan.roots) roots.insert(keyOf(r));
    const bool everything = roots.contains(std::string());
    const auto inside = [&](const std::string& key) {
        if (everything || roots.contains(key)) return true;
        for (std::size_t slash = key.rfind('/'); slash != std::string::npos && slash > 0; slash = key.rfind('/', slash - 1)) {
            if (roots.contains(key.substr(0, slash))) return true;
        }
        return false;
    };
    std::unordered_map<std::string, const DependencyFileScan*> found;
    found.reserve(scan.files.size());
    for (const DependencyFileScan& f : scan.files) found[keyOf(f.path)] = &f;

    // Lo de antes (fuera de las rutas pedidas: tal cual; dentro: lo leido ahora).
    std::vector<DependencyFileScan> files;
    files.reserve(nodes_.size() + scan.files.size());
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const std::string& key = keys_[i];
        const bool requested = inside(key);
        const auto it = found.find(key);
        if (it == found.end()) {
            if (requested) {
                changes.removed.push_back(nodes_[i].path);
                continue;
            }
            DependencyFileScan keep;
            keep.path = nodes_[i].path;
            keep.size = nodes_[i].size;
            keep.stamp = nodes_[i].stamp;
            keep.hash = nodes_[i].hash;
            keep.scanned = nodes_[i].scanned;
            keep.refs = std::move(raw_[i]);
            files.push_back(std::move(keep));
            continue;
        }
        const DependencyFileScan& now = *it->second;
        const bool same = now.size == nodes_[i].size &&
                          (now.stamp == nodes_[i].stamp || (now.hash != 0 && now.hash == nodes_[i].hash));
        if (!same) changes.modified.push_back(now.path);
        files.push_back(now);
        found.erase(it);
    }
    for (const auto& [key, f] : found) {
        changes.added.push_back(f->path);
        files.push_back(*f);
    }
    std::sort(changes.added.begin(), changes.added.end());
    std::sort(changes.removed.begin(), changes.removed.end());
    std::sort(changes.modified.begin(), changes.modified.end());

    setNodes(std::move(files));
    resolve(uuids);  // un archivo nuevo puede arreglar referencias rotas de otros
    if (changes.any()) dirty_ = true;
    return changes;
}

std::vector<std::filesystem::path> AssetDependencyGraph::changedOnDisk(bool* ok) const {
    std::vector<std::filesystem::path> changed;
    if (ok != nullptr) *ok = false;
    if (root_.empty()) return changed;
    std::vector<std::uint8_t> seen(nodes_.size(), 0);
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator it(root_, std::filesystem::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        std::error_code fe;
        if (!it->is_regular_file(fe)) continue;
        const std::string relative = relativeTo(root_, it->path());
        if (relative.empty() || skippedFile(relative)) continue;
        const std::size_t index = find(keyOf(relative));
        if (index == kNoNode) {
            changed.push_back(it->path());  // nuevo
            continue;
        }
        seen[index] = 1;
        const std::uint64_t size = it->file_size(fe);
        const auto stamp = static_cast<std::int64_t>(it->last_write_time(fe).time_since_epoch().count());
        if (size != nodes_[index].size || stamp != nodes_[index].stamp) changed.push_back(it->path());
    }
    // A medias (sin permiso, borrada mientras): no se sabe que falta.
    if (error) return {};
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        if (!seen[i]) changed.push_back(root_ / fromUtf8(nodes_[i].path));  // ya no esta
    }
    if (ok != nullptr) *ok = true;
    return changed;
}

// --- Cache ---------------------------------------------------------------------

bool AssetDependencyGraph::saveCache(const std::filesystem::path& file) const {
    if (root_.empty() || file.empty()) return false;
    nlohmann::json list = nlohmann::json::array();
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const AssetNode& n = nodes_[i];
        nlohmann::json refs = nlohmann::json::array();
        std::string uuids;
        for (const RawReference& r : raw_[i]) {
            if (r.kind == DependencyKind::Uuid) {
                if (!uuids.empty()) uuids += ' ';
                uuids += r.text;
            } else {
                refs.push_back(nlohmann::json::array({static_cast<int>(r.kind), r.text}));
            }
        }
        nlohmann::json entry{{"p", n.path}, {"s", n.size}, {"t", n.stamp}, {"r", n.scanned}};
        if (n.hash != 0) entry["h"] = n.hash;
        if (!uuids.empty()) entry["u"] = std::move(uuids);
        if (!refs.empty()) entry["d"] = std::move(refs);
        list.push_back(std::move(entry));
    }
    const nlohmann::json json{{"format", kCacheFormat}, {"version", kCacheVersion}, {"files", std::move(list)}};
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::filesystem::path temp = file;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        if (!out) return false;
    }
    std::filesystem::rename(temp, file, error);
    if (error) {
        std::filesystem::remove(temp, error);
        return false;
    }
    return true;
}

// --- Consultas -----------------------------------------------------------------

std::string AssetDependencyGraph::relative(const std::filesystem::path& path) const {
    if (path.empty() || root_.empty()) return {};
    if (path.is_relative()) {
        std::string text = utf8(path.lexically_normal());
        std::replace(text.begin(), text.end(), '\\', '/');
        if (startsWith(text, "Assets/") && !node(text)) text.erase(0, 7);
        while (startsWith(text, "./")) text.erase(0, 2);
        while (!text.empty() && text.back() == '/') text.pop_back();
        return text == "." ? std::string() : text;
    }
    std::string text = relativeTo(root_, path);
    if (text.empty()) {
        // La misma ruta escrita de otra forma (otras mayusculas en Windows, una
        // unidad con subst, un enlace): por las canonicas. Sin esto, una ruta
        // del MCP (weakly_canonical) contra un proyecto abierto como
        // "d:\juego" se quedaba "fuera de Assets" y el borrado no avisaba.
        std::error_code a, b;
        const std::filesystem::path canonical_root = std::filesystem::weakly_canonical(root_, a);
        const std::filesystem::path canonical_path = std::filesystem::weakly_canonical(path, b);
        if (!a && !b) text = relativeTo(canonical_root, canonical_path);
    }
    return text;
}

const AssetNode* AssetDependencyGraph::node(const std::string& relative) const {
    const std::size_t index = find(keyOf(relative));
    return index == kNoNode ? nullptr : &nodes_[index];
}

const AssetNode* AssetDependencyGraph::node(const Uuid& uuid) const {
    const auto it = by_uuid_.find(uuid);
    return it == by_uuid_.end() ? nullptr : &nodes_[it->second];
}

std::vector<AssetDependency> AssetDependencyGraph::dependencies(const std::string& relative) const {
    const AssetNode* n = node(relative);
    return n != nullptr ? n->dependencies : std::vector<AssetDependency>{};
}

std::vector<AssetDependency> AssetDependencyGraph::references(const std::string& relative) const {
    std::vector<AssetDependency> out;
    const std::size_t index = find(keyOf(relative));
    if (index == kNoNode) return out;
    out.reserve(inverse_[index].size());
    for (const auto& [from, kind] : inverse_[index]) out.push_back(AssetDependency{nodes_[from].path, kind});
    std::sort(out.begin(), out.end(), [](const AssetDependency& a, const AssetDependency& b) { return a.path < b.path; });
    return out;
}

std::vector<std::string> AssetDependencyGraph::filesUnder(const std::string& relative) const {
    std::vector<std::string> out;
    const std::string key = keyOf(relative);
    if (key.empty()) {
        for (const AssetNode& n : nodes_) out.push_back(n.path);
        return out;
    }
    if (const std::size_t index = find(key); index != kNoNode) {
        out.push_back(nodes_[index].path);
        return out;
    }
    const std::string prefix = key + "/";
    for (auto it = std::lower_bound(keys_.begin(), keys_.end(), prefix); it != keys_.end() && startsWith(*it, prefix); ++it) {
        out.push_back(nodes_[static_cast<std::size_t>(it - keys_.begin())].path);
    }
    return out;
}

bool AssetDependencyGraph::isFolder(const std::string& relative) const {
    const std::string key = keyOf(relative);
    return key.empty() || folders_.contains(key);
}

std::vector<std::string> AssetDependencyGraph::dependenciesRecursive(const std::vector<std::string>& roots,
                                                                     bool include_sources) const {
    std::vector<std::uint8_t> seen(nodes_.size(), 0);
    std::deque<std::size_t> queue;
    for (const std::string& root : roots) {
        for (const std::string& file : filesUnder(root)) {
            const std::size_t index = find(keyOf(file));
            if (index == kNoNode || seen[index]) continue;
            seen[index] = 1;
            queue.push_back(index);
        }
    }
    while (!queue.empty()) {
        const std::size_t index = queue.front();
        queue.pop_front();
        for (const AssetDependency& d : nodes_[index].dependencies) {
            if (d.kind == DependencyKind::Source && !include_sources) continue;
            const std::size_t to = find(keyOf(d.path));
            if (to == kNoNode || seen[to]) continue;
            seen[to] = 1;
            queue.push_back(to);
        }
    }
    std::vector<std::string> out;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        if (seen[i]) out.push_back(nodes_[i].path);
    }
    return out;
}

std::vector<ExternalReference> AssetDependencyGraph::externalReferences(const std::vector<std::string>& deleting) const {
    std::vector<std::uint8_t> gone(nodes_.size(), 0);
    std::vector<std::size_t> targets;
    for (const std::string& item : deleting) {
        for (const std::string& file : filesUnder(item)) {
            const std::size_t index = find(keyOf(file));
            if (index == kNoNode || gone[index]) continue;
            gone[index] = 1;
            targets.push_back(index);
        }
    }
    std::vector<ExternalReference> out;
    for (const std::size_t target : targets) {
        for (const auto& [user, kind] : inverse_[target]) {
            if (gone[user]) continue;
            out.push_back(ExternalReference{nodes_[user].path, nodes_[target].path, kind});
        }
    }
    std::sort(out.begin(), out.end(), [](const ExternalReference& a, const ExternalReference& b) {
        return a.target != b.target ? a.target < b.target : a.user < b.user;
    });
    return out;
}

// --- Exportar solo lo que se usa -------------------------------------------------

std::vector<std::filesystem::path> exportSettingsFiles(const std::filesystem::path& settings_folder,
                                                       const std::filesystem::path& project_file) {
    static const std::unordered_set<std::string> kEditorOnly = {
        "buildconfigs.json", "modelmaterials.json", "packages.json", "browserfavorites.txt", "editorviews.ini",
    };
    std::vector<std::filesystem::path> out;
    if (!project_file.empty()) out.push_back(project_file);
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(settings_folder, std::filesystem::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code fe;
        if (!it->is_regular_file(fe)) continue;
        // Solo los de la raiz de ProjectSettings son del editor (Localization/ es del juego).
        const bool top = it.depth() == 0;
        const std::string name = lower(utf8(it->path().filename()));
        if (top && kEditorOnly.contains(name)) continue;
        const std::string extension = extensionOf(name);
        if (extension == ".json" || extension == ".ini" || extension == ".txt" || extension == ".cfg") out.push_back(it->path());
    }
    std::sort(out.begin() + (project_file.empty() ? 0 : 1), out.end());
    return out;
}

const std::vector<std::string>& engineConventionFiles() {
    // CramionEditor/player/PlayerMain.cpp (draw_touch): si faltan, la
    // interfaz tactil sale con circulos y la fuente de ImGui.
    static const std::vector<std::string> kFiles = {
        "UI/Pixel/Fuentes/HorizonzPixel-Bold.ttf",
        "UI/Pixel/medallon.png",
        "UI/Pixel/orbe_marco.png",
    };
    return kFiles;
}

bool alwaysExportedFolder(const std::string& relative) {
    const std::string key = lower(keyOf(relative));
    // Resources a cualquier profundidad (como Unity).
    if (startsWith(key, "resources/") || key.find("/resources/") != std::string::npos) return true;
    for (const char* folder : {"mods/", "texturepacks/", "presets/"}) {
        if (startsWith(key, folder)) return true;
    }
    return false;
}

ExportSelection selectUsedAssets(const AssetDependencyGraph& graph, const ExportRoots& roots) {
    ExportSelection selection;
    std::vector<std::string> starts;
    // Una ruta (relativa a Assets o absoluta) o un UUID. Si ya no esta
    // (renombrada, borrada) se apunta para el informe.
    const auto add = [&](const std::string& item) {
        if (item.empty()) return;
        if (const Uuid uuid = Uuid::parse(item); uuid.valid()) {
            if (const AssetNode* n = graph.node(uuid)) starts.push_back(n->path);
            else selection.missing_roots.push_back(item);
            return;
        }
        const std::string relative = graph.relative(fromUtf8(item));
        if (!relative.empty() && (graph.node(relative) != nullptr || graph.isFolder(relative))) {
            starts.push_back(relative);
        } else {
            selection.missing_roots.push_back(item);
        }
    };
    // Escenas de la compilacion (o todas).
    if (roots.scenes.empty()) {
        for (const AssetNode& n : graph.nodes()) {
            if (extensionOf(n.path) == ".crscene") starts.push_back(n.path);
        }
    } else {
        for (const std::string& scene : roots.scenes) add(scene);
    }
    // Lista explicita y carpetas que siempre van.
    for (const std::string& item : roots.always) add(item);
    std::sort(selection.missing_roots.begin(), selection.missing_roots.end());
    selection.missing_roots.erase(std::unique(selection.missing_roots.begin(), selection.missing_roots.end()),
                                  selection.missing_roots.end());
    for (const AssetNode& n : graph.nodes()) {
        const std::string extension = extensionOf(n.path);
        if (alwaysExportedFolder(n.path) || (roots.include_code && isCode(extension))) starts.push_back(n.path);
    }
    // Lo que el reproductor carga por su nombre, si el proyecto lo tiene.
    if (roots.engine_files) {
        for (const std::string& file : engineConventionFiles()) {
            if (const AssetNode* n = graph.node(file)) starts.push_back(n->path);
        }
    }
    // Lo que nombran los scripts de C++ y los Visual Scripts (heuristica).
    if (roots.code_literals) {
        for (const AssetNode& n : graph.nodes()) {
            const std::string extension = extensionOf(n.path);
            if (!isCode(extension) && extension != ".crgraph") continue;
            for (const AssetDependency& d : n.dependencies) {
                if (d.kind != DependencyKind::Source) starts.push_back(d.path);
            }
        }
    }
    // Lo que nombran los ajustes del proyecto.
    for (const std::filesystem::path& file : roots.settings_files) {
        std::string text;
        if (!readFile(file, text, 64ull << 20)) continue;
        for (const AssetDependency& d : graph.resolveText(text, false)) starts.push_back(d.path);
    }
    std::sort(starts.begin(), starts.end());
    starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
    selection.roots = starts;

    const std::vector<std::string> used = graph.dependenciesRecursive(starts, /*include_sources=*/false);
    std::unordered_set<std::string> keep;
    keep.reserve(used.size());
    for (const std::string& path : used) keep.insert(keyOf(path));
    for (const AssetNode& n : graph.nodes()) {
        if (keep.contains(keyOf(n.path))) {
            selection.included.push_back(n.path);
            selection.included_bytes += n.size;
            for (const std::string& m : n.missing) selection.missing.push_back(n.path + ": " + m);
        } else {
            selection.excluded.push_back(n.path);
            selection.excluded_sizes.push_back(n.size);
            selection.excluded_bytes += n.size;
        }
    }
    return selection;
}

std::string exportSelectionReport(const ExportSelection& selection, std::size_t max_lines) {
    const auto mb = [](std::uint64_t bytes) {
        char text[32];
        if (bytes < 1024 * 1024) std::snprintf(text, sizeof(text), "%.1f KB", static_cast<double>(bytes) / 1024.0);
        else std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        return std::string(text);
    };
    std::ostringstream out;
    const std::uint64_t total = selection.included_bytes + selection.excluded_bytes;
    out << "Solo lo usado: " << selection.included.size() << " archivo(s) de Assets (" << mb(selection.included_bytes)
        << "); fuera " << selection.excluded.size() << " (" << mb(selection.excluded_bytes) << ", "
        << (total > 0 ? static_cast<int>(100.0 * static_cast<double>(selection.excluded_bytes) / static_cast<double>(total) + 0.5) : 0)
        << " % de Assets). Raices: " << selection.roots.size() << ".\n";
    if (!selection.missing_roots.empty()) {
        // Una escena renombrada o borrada que sigue en la lista: no arrastra nada.
        out << "No existen (escenas de la compilacion o lista Siempre; quitalas o corrige la ruta):\n";
        for (const std::string& m : selection.missing_roots) out << "  " << m << "\n";
    }
    if (!selection.excluded.empty()) {
        out << "Excluidos, de mayor a menor (no los usa ninguna escena de la compilacion, Resources, la lista ni el codigo):\n";
        std::vector<std::size_t> order(selection.excluded.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        const auto size = [&](std::size_t i) { return i < selection.excluded_sizes.size() ? selection.excluded_sizes[i] : 0; };
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return size(a) > size(b); });
        std::size_t lines = 0;
        for (const std::size_t i : order) {
            if (lines++ >= max_lines) {
                out << "  ... y " << (order.size() - max_lines) << " mas\n";
                break;
            }
            out << "  " << selection.excluded[i] << "  (" << mb(size(i)) << ")\n";
        }
    }
    if (!selection.missing.empty()) {
        out << "Posibles referencias rotas en lo exportado (" << selection.missing.size() << "):\n";
        std::size_t lines = 0;
        for (const std::string& m : selection.missing) {
            if (lines++ >= max_lines) {
                out << "  ... y " << (selection.missing.size() - max_lines) << " mas\n";
                break;
            }
            out << "  " << m << "\n";
        }
    }
    return out.str();
}

// --- Recarga en caliente ---------------------------------------------------------

std::uint32_t hotReloadTargets(const std::string& relative, const AssetDependencyGraph* graph) {
    const std::string extension = extensionOf(keyOf(relative));
    static const std::unordered_set<std::string> kImages = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".psd",
                                                            ".tif", ".tiff", ".dds", ".hdr", ".exr", ".gif"};
    if (extension == ".crshader" || extension == ".glsl") return kReloadShader;  // y sus #include
    if (extension == ".crterrain") return kReloadTerrainData;
    if (extension == ".crprefab") return kReloadPrefab;
    if (extension == ".crvfx") return kReloadEffect;
    if (extension == ".crsprite" || extension == ".crtileset") return kReloadSprite;
    if (extension == ".mp4" || extension == ".webm" || extension == ".mov" || extension == ".mkv" || extension == ".avi" ||
        extension == ".m4v") {
        return kReloadVideo;
    }
    if (extension == ".crdata") {
        // Modelo o cielo: lo dice su tipo (la base de datos); sin saberlo, los dos.
        return kReloadModel | kReloadEnvironment;
    }
    if (!kImages.contains(extension)) return kReloadNone;
    constexpr std::uint32_t kAnyImage =
        kReloadMaterialTexture | kReloadTerrainLayer | kReloadSprite | kReloadUiImage | kReloadEffect;
    if (graph == nullptr || !graph->ready()) return kAnyImage;
    const std::vector<AssetDependency> users = graph->references(relative);
    if (users.empty()) return kAnyImage;  // aun nadie (o un script que la arma por partes)
    std::uint32_t targets = 0;
    for (const AssetDependency& user : users) {
        const std::string user_extension = extensionOf(keyOf(user.path));
        if (user_extension == ".crmat") targets |= kReloadMaterialTexture;
        else if (user_extension == ".crtileset" || user_extension == ".crsprite") targets |= kReloadSprite;
        else if (user_extension == ".crui") targets |= kReloadUiImage;
        else if (user_extension == ".crvfx") targets |= kReloadEffect;
        else if (user_extension == ".crdata") targets |= kReloadModel;
        else targets |= kAnyImage;  // escena, prefab, codigo: decal, terreno, sprite, UI...
    }
    return targets;
}

}  // namespace cramion::assets
