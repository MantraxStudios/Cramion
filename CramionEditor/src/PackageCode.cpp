// Codigo C++ en los paquetes de la Cramion Store (ver PackageCode.h).

#include "PackageCode.h"

#include "CramionCore/scripting/CppScripts.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <system_error>

namespace cramion::editor::packagecode {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

std::string utf8(const fs::path& p) {
    const std::u8string s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}

std::string lowerExtension(const fs::path& file) {
    std::string ext = utf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

}  // namespace

bool isCodeFile(const fs::path& file) {
    static const std::array<const char*, 14> kCode = {".cpp", ".cc", ".cxx", ".c++", ".c", ".h", ".hh", ".hpp",
                                                       ".hxx", ".h++", ".inl", ".ipp", ".tpp", ".ixx"};
    const std::string ext = lowerExtension(file);
    return std::find_if(kCode.begin(), kCode.end(), [&](const char* e) { return ext == e; }) != kCode.end();
}

std::vector<std::string> codeFilesIn(const fs::path& folder) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || !isCodeFile(it->path())) continue;
        out.push_back(utf8(fs::relative(it->path(), folder, file_ec)));
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string trustKey(const std::string& registry, const std::string& store_user, std::uint64_t store_user_id) {
    if (registry.empty() || store_user.empty()) return {};
    std::string base = registry;
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + "#" + store_user + (store_user_id != 0 ? "#" + std::to_string(store_user_id) : std::string());
}

TrustList loadTrust(const fs::path& file) {
    TrustList trust;
    std::ifstream in(file);
    const json j = json::parse(in, nullptr, false);
    if (j.is_object() && j.contains("authors") && j["authors"].is_array()) {
        for (const json& a : j["authors"]) {
            if (a.is_string() && !a.get<std::string>().empty()) trust.authors.insert(a.get<std::string>());
        }
    }
    return trust;
}

bool saveTrust(const fs::path& file, const TrustList& trust) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::trunc);
    out << json{{"authors", json(std::vector<std::string>(trust.authors.begin(), trust.authors.end()))}}.dump(2);
    return static_cast<bool>(out);
}

Decision decide(const std::vector<std::string>& code_files, const std::string& trust_key, const TrustList& trust,
                Policy policy) {
    if (code_files.empty()) return Decision::NoCode;
    switch (policy) {
        case Policy::Allow: return Decision::Allow;
        case Policy::Block: return Decision::Block;  // el MCP necesita allow_cpp aunque el autor sea de confianza
        case Policy::Ask: break;
    }
    if (!trust_key.empty() && trust.authors.count(trust_key) > 0) return Decision::Allow;
    return Decision::Ask;
}

bool isBlocked(const fs::path& package_folder) {
    std::error_code ec;
    return fs::exists(package_folder / scripting::kCppBlockedMarker, ec);
}

bool setBlocked(const fs::path& package_folder, bool blocked, const std::vector<std::string>& code_files, std::string* error) {
    const fs::path marker = package_folder / scripting::kCppBlockedMarker;
    std::error_code ec;
    if (!blocked) {
        fs::remove(marker, ec);
        if (ec && error != nullptr) *error = "No se pudo quitar " + utf8(marker) + ": " + ec.message();
        return !ec;
    }
    fs::create_directories(package_folder, ec);
    std::ofstream out(marker, std::ios::trunc);
    out << "Codigo C++ de este paquete sin permiso: Cramion no lo compila (ni en el editor ni al exportar).\n"
           "Para permitirlo: Ventana > Package Manager, el paquete, \"Permitir el codigo\".\n\n";
    for (const std::string& f : code_files) out << f << "\n";
    out.close();
    if (!out) {
        if (error != nullptr) *error = "No se pudo escribir " + utf8(marker);
        return false;
    }
    return true;
}

void touch(const fs::path& package_folder, const std::vector<std::string>& code_files) {
    const auto now = fs::file_time_type::clock::now();
    for (const std::string& f : code_files) {
        std::error_code ec;
        fs::last_write_time(package_folder / fs::path(std::u8string(f.begin(), f.end())), now, ec);
    }
}

}  // namespace cramion::editor::packagecode
