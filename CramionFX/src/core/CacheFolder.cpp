#include "CacheFolder.h"

#include <CramionFX/core/Vfs.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <thread>

namespace cramion::core {

CacheFolders::CacheFolders(const char* variable) : override_(std::getenv(variable)) {}

void CacheFolders::setOwn(const std::filesystem::path& folder) {
    const std::lock_guard<std::mutex> lock(mutex_);
    own_ = folder;
}

void CacheFolders::setShipped(const std::filesystem::path& folder) {
    const std::lock_guard<std::mutex> lock(mutex_);
    shipped_ = folder;
}

std::filesystem::path CacheFolders::own() const {
    if (override_ != nullptr) {
        return std::strcmp(override_, "0") == 0 ? std::filesystem::path() : std::filesystem::path(override_);
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    return own_;
}

std::filesystem::path CacheFolders::shipped() const {
    if (override_ != nullptr) return {};
    const std::lock_guard<std::mutex> lock(mutex_);
    return shipped_;
}

std::filesystem::path cacheFileName(const std::filesystem::path& folder, std::uint64_t key, const char* extension) {
    char name[32];
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(key));
    return folder / (std::string(name) + extension);
}

bool readCacheFile(const std::filesystem::path& file, std::size_t least, std::vector<std::uint8_t>& bytes) {
    vfs::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamsize size = in.tellg();
    if (size < static_cast<std::streamsize>(least)) return false;
    bytes.resize(static_cast<std::size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), size);
    return static_cast<bool>(in);
}

bool writeCacheFile(const std::filesystem::path& file, const std::vector<std::uint8_t>& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const auto moment = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::path temporary = file;
    temporary += ".tmp" + std::to_string((std::hash<std::thread::id>{}(std::this_thread::get_id()) ^ moment) & 0xFFFFFFFFu);
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            std::filesystem::remove(temporary, ec);
            return false;
        }
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) {
        std::error_code remove_ec;
        std::filesystem::remove(temporary, remove_ec);
        return false;
    }
    return true;
}

void touchCacheFile(const std::filesystem::path& file) {
    std::error_code ec;
    const auto now = std::filesystem::file_time_type::clock::now();
    const auto time = std::filesystem::last_write_time(file, ec);
    if (!ec && now - time > std::chrono::hours(24)) std::filesystem::last_write_time(file, now, ec);
}

void trimCacheFolder(const std::filesystem::path& folder, const char* extension, std::uintmax_t limit,
                     const std::filesystem::path& keep) {
    struct Entry {
        std::filesystem::file_time_type time;
        std::uintmax_t size = 0;
        std::filesystem::path path;
    };
    std::vector<Entry> entries;
    std::uintmax_t total = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != extension) continue;
        std::error_code entry_ec;
        const std::uintmax_t size = it->file_size(entry_ec);
        const std::filesystem::file_time_type time = it->last_write_time(entry_ec);
        if (entry_ec) continue;
        total += size;
        if (it->path() != keep) entries.push_back(Entry{time, size, it->path()});
    }
    if (total <= limit) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
    for (const Entry& entry : entries) {
        if (total <= limit) break;
        std::error_code remove_ec;
        if (std::filesystem::remove(entry.path, remove_ec)) total -= entry.size;
    }
}

}  // namespace cramion::core
