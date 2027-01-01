#include "BuildConfig.h"

#include <CramionFX/asset/ImageFile.h>

#include <nlohmann/json.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>

namespace cramion::editor {

using json = nlohmann::json;

BuildConfig& BuildConfigs::current() {
    if (configs.empty()) configs.emplace_back();
    active = std::clamp(active, 0, static_cast<int>(configs.size()) - 1);
    return configs[static_cast<std::size_t>(active)];
}

BuildConfigs loadBuildConfigs(const std::filesystem::path& file) {
    BuildConfigs out;
    std::ifstream in(file, std::ios::binary);
    if (in) {
        try {
            const json root = json::parse(in);
            out.active = root.value("active", 0);
            for (const json& c : root.value("configs", json::array())) {
                BuildConfig b;
                b.name = c.value("name", b.name);
                b.game_name = c.value("game_name", b.game_name);
                b.version = c.value("version", b.version);
                b.version_in_title = c.value("version_in_title", b.version_in_title);
                b.icon = c.value("icon", b.icon);
                b.startup_scene = c.value("startup_scene", b.startup_scene);
                b.window_mode = std::clamp(c.value("window_mode", b.window_mode), 0, 3);
                b.width = std::clamp(c.value("width", b.width), 320, 16384);
                b.height = std::clamp(c.value("height", b.height), 240, 16384);
                b.static_batching = c.value("static_batching", b.static_batching);
                b.show_fps = c.value("show_fps", b.show_fps);
                b.show_engine_loading = c.value("show_engine_loading", b.show_engine_loading);
                b.vr = c.value("vr", b.vr);
                b.dedicated_server = c.value("dedicated_server", b.dedicated_server);
                b.script_sources = c.value("script_sources", b.script_sources);
                b.allow_mods = c.value("allow_mods", b.allow_mods);
                b.graphics_lock = c.value("graphics_lock", b.graphics_lock);
                b.crash_report_url = c.value("crash_report_url", b.crash_report_url);
                {
                    const std::string platform = c.value("platform", std::string("windows"));
                    b.platform = platform == "android" ? BuildPlatform::Android
                                 : platform == "linux" ? BuildPlatform::Linux
                                                       : BuildPlatform::Windows;
                }
                if (const auto st = c.find("steam"); st != c.end() && st->is_object()) {
                    b.steam.enabled = st->value("enabled", b.steam.enabled);
                    b.steam.app_id = st->value("app_id", b.steam.app_id);
                    b.steam.ship_appid_file = st->value("appid_file", b.steam.ship_appid_file);
                    b.steam.restart_if_necessary = st->value("restart", b.steam.restart_if_necessary);
                    b.steam.dll = st->value("dll", b.steam.dll);
                }
                if (const auto a = c.find("android"); a != c.end() && a->is_object()) {
                    AndroidBuildSettings& s = b.android;
                    s.package = a->value("package", s.package);
                    s.version_code = std::max(1, a->value("version_code", s.version_code));
                    s.min_sdk = std::clamp(a->value("min_sdk", s.min_sdk), 26, 40);
                    s.target_sdk = std::clamp(a->value("target_sdk", s.target_sdk), s.min_sdk, 40);
                    s.orientation = std::clamp(a->value("orientation", s.orientation), 0, 4);
                    s.make_apk = a->value("apk", s.make_apk);
                    s.make_aab = a->value("aab", s.make_aab);
                    if (!s.make_apk && !s.make_aab) s.make_apk = true;
                    s.split_obb = a->value("obb", s.split_obb);
                    s.x86_64 = a->value("x86_64", s.x86_64);
                    s.armeabi_v7a = a->value("armeabi_v7a", s.armeabi_v7a);
                    s.internet = a->value("internet", s.internet);
                    s.vibrate = a->value("vibrate", s.vibrate);
                    s.record_audio = a->value("record_audio", s.record_audio);
                    s.icon = a->value("icon", s.icon);
                    s.keystore = a->value("keystore", s.keystore);
                    s.key_alias = a->value("key_alias", s.key_alias);
                    s.quality = std::clamp(a->value("quality", s.quality), 0, 3);
                    s.target_fps = std::clamp(a->value("target_fps", s.target_fps), 15, 240);
                    s.resolution = std::clamp(a->value("resolution", s.resolution), -1, 4320);
                    s.texture_format = std::clamp(a->value("texture_format", s.texture_format), 0, 2);
                    s.allow_backup = a->value("allow_backup", s.allow_backup);
                }
                b.verify_assets = std::clamp(c.value("verify_assets", b.verify_assets), 0, 2);
                b.export_only_used = c.value("export_only_used", b.export_only_used);
                b.pack_mode = std::clamp(c.value("pack_mode", b.pack_mode), 0, 2);
                const auto strings = [&](const char* key, std::vector<std::string>& list) {
                    if (const auto it = c.find(key); it != c.end() && it->is_array()) {
                        for (const json& v : *it) {
                            if (v.is_string() && !v.get<std::string>().empty()) list.push_back(v.get<std::string>());
                        }
                    }
                };
                strings("build_scenes", b.build_scenes);
                strings("always_include", b.always_include);
                strings("loose_files", b.loose_files);
                out.configs.push_back(std::move(b));
            }
        } catch (const std::exception&) {
            out.configs.clear();
        }
    }
    if (out.configs.empty()) out.configs.emplace_back();
    out.current();  // active dentro del rango
    return out;
}

bool saveBuildConfigs(const std::filesystem::path& file, const BuildConfigs& configs) {
    json list = json::array();
    for (const BuildConfig& b : configs.configs) {
        list.push_back({{"name", b.name},
                        {"game_name", b.game_name},
                        {"version", b.version},
                        {"version_in_title", b.version_in_title},
                        {"icon", b.icon},
                        {"startup_scene", b.startup_scene},
                        {"window_mode", b.window_mode},
                        {"width", b.width},
                        {"height", b.height},
                        {"static_batching", b.static_batching},
                        {"show_fps", b.show_fps},
                        {"show_engine_loading", b.show_engine_loading},
                        {"vr", b.vr},
                        {"dedicated_server", b.dedicated_server},
                        {"script_sources", b.script_sources},
                        {"allow_mods", b.allow_mods},
                        {"graphics_lock", b.graphics_lock},
                        {"crash_report_url", b.crash_report_url},
                        {"platform", b.platform == BuildPlatform::Android ? "android"
                                     : b.platform == BuildPlatform::Linux ? "linux"
                                                                          : "windows"}});
        list.back()["steam"] = {{"enabled", b.steam.enabled},
                                {"app_id", b.steam.app_id},
                                {"appid_file", b.steam.ship_appid_file},
                                {"restart", b.steam.restart_if_necessary},
                                {"dll", b.steam.dll}};
        const AndroidBuildSettings& s = b.android;
        list.back()["android"] = {{"package", s.package},
                                  {"version_code", s.version_code},
                                  {"min_sdk", s.min_sdk},
                                  {"target_sdk", s.target_sdk},
                                  {"orientation", s.orientation},
                                  {"apk", s.make_apk},
                                  {"aab", s.make_aab},
                                  {"obb", s.split_obb},
                                  {"x86_64", s.x86_64},
                                  {"armeabi_v7a", s.armeabi_v7a},
                                  {"internet", s.internet},
                                  {"vibrate", s.vibrate},
                                  {"record_audio", s.record_audio},
                                  {"icon", s.icon},
                                  {"keystore", s.keystore},
                                  {"key_alias", s.key_alias},
                                  {"quality", s.quality},
                                  {"target_fps", s.target_fps},
                                  {"resolution", s.resolution},
                                  {"texture_format", s.texture_format},
                                  {"allow_backup", s.allow_backup}};
        list.back()["verify_assets"] = b.verify_assets;
        // Exportar solo lo usado (las versiones de antes no lo leen: va todo).
        list.back()["export_only_used"] = b.export_only_used;
        list.back()["build_scenes"] = b.build_scenes;
        list.back()["always_include"] = b.always_include;
        list.back()["pack_mode"] = b.pack_mode;
        list.back()["loose_files"] = b.loose_files;
    }
    const json root = {{"format", "CramionBuildConfigs"}, {"version", 1}, {"active", configs.active}, {"configs", list}};
    std::error_code e;
    std::filesystem::create_directories(file.parent_path(), e);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << root.dump(2);
    return static_cast<bool>(out);
}

std::string buildConfigIni(const BuildConfig& config, const std::string& game_name) {
    std::string title = game_name;
    if (config.version_in_title && !config.version.empty()) title += " " + config.version;
    std::ostringstream ini;
    ini << "title=" << title << "\n";
    ini << "version=" << config.version << "\n";
    ini << "window=" << config.window_mode << "\n";
    ini << "width=" << config.width << "\n";
    ini << "height=" << config.height << "\n";
    ini << "show_fps=" << (config.show_fps ? 1 : 0) << "\n";
    if (config.show_engine_loading) ini << "show_engine_loading=1\n";
    if (config.allow_mods) ini << "mods=1\n";
    // Android tiene su propio perfil (android_quality); el bloqueo es del escritorio.
    if (config.graphics_lock && config.platform != BuildPlatform::Android) ini << "graphics_lock=1\n";
    if (config.vr && config.platform == BuildPlatform::Windows) ini << "vr=1\n";
    // Sin saltos de linea ni espacios (una linea de game.ini).
    if (!config.crash_report_url.empty() &&
        config.crash_report_url.find_first_of(" \t\r\n") == std::string::npos) {
        ini << "crash_report_url=" << config.crash_report_url << "\n";
    }
    if (config.steam.enabled && config.platform != BuildPlatform::Android) {
        ini << "steam_app_id=" << config.steam.app_id << "\n";
        if (config.steam.restart_if_necessary) ini << "steam_restart=1\n";
    }
    if (config.platform == BuildPlatform::Android) {
        ini << "platform=android\n";
        ini << "android_quality=" << config.android.quality << "\n";
        ini << "android_fps=" << config.android.target_fps << "\n";
        ini << "android_resolution=" << config.android.resolution << "\n";
    }
    // Comprobacion de los assets al arrancar: sin la linea, la rapida.
    if (config.verify_assets == 0) ini << "verify_assets=none\n";
    if (config.verify_assets == 2) ini << "verify_assets=full\n";
    // El paquete en su sitio (3.1) salvo que se pida descomprimirlo.
    if (config.pack_mode == 1) ini << "pack_mode=extraer\n";
    if (config.pack_mode != 1) {
        std::string loose;
        for (const std::string& item : config.loose_files) {
            if (item.find_first_of(";\r\n") == std::string::npos) loose += (loose.empty() ? "" : ";") + item;
        }
        if (!loose.empty()) ini << "pack_loose=" << loose << "\n";
    }
    return ini.str();
}

// -----------------------------------------------------------------------------
// Icono del .exe
// -----------------------------------------------------------------------------

namespace {

std::string lowerExtension(const std::filesystem::path& file) {
    std::string e = file.extension().string();
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

#if !defined(_WIN32)
// Los tipos de los iconos de Windows (el formato .ico es el mismo).
using WORD = std::uint16_t;
using DWORD = std::uint32_t;
using BYTE = std::uint8_t;
#endif

struct IconImage {
    int width = 0;   // 256 se escribe 0 en el directorio
    int height = 0;
    int colors = 0;
    int planes = 1;
    int bits = 32;
    std::vector<std::uint8_t> data;  // DIB (o PNG si venia asi en el .ico)
};

#pragma pack(push, 2)
struct GroupHeader {
    WORD reserved;
    WORD type;
    WORD count;
};
struct GroupEntry {
    BYTE width;
    BYTE height;
    BYTE colors;
    BYTE reserved;
    WORD planes;
    WORD bits;
    DWORD bytes;
    WORD id;
};
#pragma pack(pop)

template <typename T>
T readAt(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    T value{};
    if (offset + sizeof(T) <= bytes.size()) std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return value;
}

// Un .ico: sus imagenes tal cual (DIB o PNG).
bool readIco(const std::filesystem::path& file, std::vector<IconImage>& images, std::string* error) {
    std::ifstream in(file, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < 6 || readAt<WORD>(bytes, 0) != 0 || readAt<WORD>(bytes, 2) != 1) {
        if (error) *error = "no es un .ico valido";
        return false;
    }
    const int count = readAt<WORD>(bytes, 4);
    for (int i = 0; i < count; ++i) {
        const std::size_t entry = 6 + static_cast<std::size_t>(i) * 16;
        if (entry + 16 > bytes.size()) break;
        IconImage image;
        image.width = bytes[entry] == 0 ? 256 : bytes[entry];
        image.height = bytes[entry + 1] == 0 ? 256 : bytes[entry + 1];
        image.colors = bytes[entry + 2];
        image.planes = readAt<WORD>(bytes, entry + 4);
        image.bits = readAt<WORD>(bytes, entry + 6);
        const DWORD size = readAt<DWORD>(bytes, entry + 8);
        const DWORD offset = readAt<DWORD>(bytes, entry + 12);
        if (static_cast<std::size_t>(offset) + size > bytes.size() || size == 0) continue;
        image.data.assign(bytes.begin() + offset, bytes.begin() + offset + size);
        images.push_back(std::move(image));
    }
    if (images.empty() && error) *error = "el .ico no tiene imagenes";
    return !images.empty();
}

#if defined(_WIN32)
// Imagen cuadrada de `size` px (centrada, fondo transparente) como DIB de
// 32 bits para un icono.
IconImage dibIcon(const asset::ImageRgba8& source, int size) {
    IconImage icon;
    icon.width = icon.height = size;
    const std::size_t row_mask = static_cast<std::size_t>((size + 31) / 32) * 4;
    BITMAPINFOHEADER header{};
    header.biSize = sizeof(BITMAPINFOHEADER);
    header.biWidth = size;
    header.biHeight = size * 2;  // color + mascara
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biCompression = BI_RGB;
    header.biSizeImage = static_cast<DWORD>(static_cast<std::size_t>(size) * size * 4 + row_mask * size);
    icon.data.resize(sizeof(header) + header.biSizeImage, 0);
    std::memcpy(icon.data.data(), &header, sizeof(header));
    std::uint8_t* pixels = icon.data.data() + sizeof(header);
    const int ox = (size - static_cast<int>(source.width)) / 2;
    const int oy = (size - static_cast<int>(source.height)) / 2;
    for (int y = 0; y < static_cast<int>(source.height); ++y) {
        const int ty = oy + y;
        if (ty < 0 || ty >= size) continue;
        const int row = size - 1 - ty;  // DIB: de abajo arriba
        for (int x = 0; x < static_cast<int>(source.width); ++x) {
            const int tx = ox + x;
            if (tx < 0 || tx >= size) continue;
            const std::uint8_t* s = &source.pixels[(static_cast<std::size_t>(y) * source.width + x) * 4];
            std::uint8_t* d = pixels + (static_cast<std::size_t>(row) * size + tx) * 4;
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
            d[3] = s[3];
        }
    }
    return icon;  // la mascara AND queda a cero: manda el alfa
}

bool makeIconImages(const std::filesystem::path& file, std::vector<IconImage>& images, std::string* error) {
    if (lowerExtension(file) == ".ico") return readIco(file, images, error);
    asset::ImageRgba8 full;
    if (!asset::loadImageRgba8(file, full) || full.width == 0 || full.height == 0) {
        if (error) *error = "no se pudo leer la imagen";
        return false;
    }
    const int largest = static_cast<int>(std::max(full.width, full.height));
    for (const int size : {256, 128, 64, 48, 32, 24, 16}) {
        if (size > largest && size != 16) continue;  // sin agrandar (16 siempre)
        asset::ImageRgba8 image;
        if (size >= largest) {
            image = full;
        } else if (!asset::loadImageRgba8(file, image, static_cast<std::uint32_t>(size))) {
            continue;
        }
        images.push_back(dibIcon(image, size));
    }
    if (images.empty() && error) *error = "no se pudo hacer el icono";
    return !images.empty();
}

struct ResourceId {
    WORD id;
    WORD language;
};

BOOL CALLBACK collectLanguages(HMODULE, LPCWSTR, LPCWSTR, WORD language, LONG_PTR param) {
    reinterpret_cast<std::vector<WORD>*>(param)->push_back(language);
    return TRUE;
}

BOOL CALLBACK collectIcons(HMODULE module, LPCWSTR type, LPWSTR name, LONG_PTR param) {
    if (!IS_INTRESOURCE(name)) return TRUE;
    std::vector<WORD> languages;
    EnumResourceLanguagesW(module, type, name, collectLanguages, reinterpret_cast<LONG_PTR>(&languages));
    auto* out = reinterpret_cast<std::vector<ResourceId>*>(param);
    for (const WORD language : languages) out->push_back(ResourceId{static_cast<WORD>(reinterpret_cast<ULONG_PTR>(name)), language});
    return TRUE;
}
#endif

}  // namespace

bool isIconSource(const std::filesystem::path& file) {
    const std::string e = lowerExtension(file);
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".tga" || e == ".bmp" || e == ".ico";
}

bool setExeIcon(const std::filesystem::path& exe, const std::filesystem::path& image, std::string* error) {
#if !defined(_WIN32)
    // Los ejecutables de Linux (ELF) no llevan icono: va en el .desktop.
    (void)exe;
    (void)image;
    if (error) *error = "el icono dentro del ejecutable es solo de Windows (en Linux va en el .desktop)";
    return false;
#else
    std::vector<IconImage> images;
    if (!makeIconImages(image, images, error)) return false;

    // Lo que ya tiene: el grupo 1 (idioma) y sus imagenes (se quitan las viejas).
    std::vector<WORD> group_languages;
    std::vector<ResourceId> old_icons;
    if (HMODULE module = LoadLibraryExW(exe.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)) {
        EnumResourceLanguagesW(module, RT_GROUP_ICON, MAKEINTRESOURCEW(1), collectLanguages,
                               reinterpret_cast<LONG_PTR>(&group_languages));
        EnumResourceNamesW(module, RT_ICON, collectIcons, reinterpret_cast<LONG_PTR>(&old_icons));
        FreeLibrary(module);
    }
    const WORD language = group_languages.empty() ? MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL) : group_languages.front();

    std::vector<std::uint8_t> group(sizeof(GroupHeader) + sizeof(GroupEntry) * images.size());
    GroupHeader header{0, 1, static_cast<WORD>(images.size())};
    std::memcpy(group.data(), &header, sizeof(header));
    for (std::size_t i = 0; i < images.size(); ++i) {
        const IconImage& img = images[i];
        GroupEntry entry{};
        entry.width = static_cast<BYTE>(img.width >= 256 ? 0 : img.width);
        entry.height = static_cast<BYTE>(img.height >= 256 ? 0 : img.height);
        entry.colors = static_cast<BYTE>(img.colors);
        entry.planes = static_cast<WORD>(img.planes);
        entry.bits = static_cast<WORD>(img.bits);
        entry.bytes = static_cast<DWORD>(img.data.size());
        entry.id = static_cast<WORD>(i + 1);
        std::memcpy(group.data() + sizeof(GroupHeader) + i * sizeof(GroupEntry), &entry, sizeof(entry));
    }

    // El antivirus puede tener el .exe recien copiado abierto un momento.
    for (int attempt = 0; attempt < 6; ++attempt) {
        HANDLE update = BeginUpdateResourceW(exe.c_str(), FALSE);
        if (update == nullptr) {
            Sleep(250);
            continue;
        }
        bool ok = true;
        for (const ResourceId& old : old_icons) {
            const bool replaced = old.language == language && old.id >= 1 && old.id <= images.size();
            if (!replaced) UpdateResourceW(update, RT_ICON, MAKEINTRESOURCEW(old.id), old.language, nullptr, 0);
        }
        for (const WORD other : group_languages) {
            if (other != language) UpdateResourceW(update, RT_GROUP_ICON, MAKEINTRESOURCEW(1), other, nullptr, 0);
        }
        for (std::size_t i = 0; i < images.size() && ok; ++i) {
            ok = UpdateResourceW(update, RT_ICON, MAKEINTRESOURCEW(static_cast<WORD>(i + 1)), language,
                                 images[i].data.data(), static_cast<DWORD>(images[i].data.size())) != FALSE;
        }
        ok = ok && UpdateResourceW(update, RT_GROUP_ICON, MAKEINTRESOURCEW(1), language, group.data(),
                                   static_cast<DWORD>(group.size())) != FALSE;
        if (EndUpdateResourceW(update, ok ? FALSE : TRUE) && ok) return true;
        Sleep(250);
    }
    if (error) *error = "Windows no dejo cambiar el icono del .exe (error " + std::to_string(GetLastError()) + ")";
    return false;
#endif
}

bool writeIconPng(const std::filesystem::path& image, const std::filesystem::path& png, int size, std::string* error) {
    if (lowerExtension(image) == ".ico") {
        // Del .ico, la imagen mas grande; las de 256 suelen ir como PNG tal cual.
        std::vector<IconImage> images;
        if (!readIco(image, images, error)) return false;
        const IconImage* best = nullptr;
        for (const IconImage& i : images) {
            const bool is_png = i.data.size() > 8 && std::memcmp(i.data.data(), "\x89PNG", 4) == 0;
            if (is_png && (best == nullptr || i.width > best->width)) best = &i;
        }
        if (best == nullptr) {
            if (error) *error = "el .ico no tiene imagenes PNG (usa un PNG como icono)";
            return false;
        }
        std::ofstream out(png, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(best->data.data()), static_cast<std::streamsize>(best->data.size()));
        if (!out) {
            if (error) *error = "no se pudo escribir " + png.string();
            return false;
        }
        return true;
    }
    asset::ImageRgba8 picture;
    if (!asset::loadImageRgba8(image, picture, static_cast<std::uint32_t>(std::max(size, 16))) || picture.width == 0) {
        if (error) *error = "no se pudo leer la imagen";
        return false;
    }
    if (!asset::saveImagePng(png, picture)) {
        if (error) *error = "no se pudo escribir " + png.string();
        return false;
    }
    return true;
}

}  // namespace cramion::editor
