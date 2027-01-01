// GLSL -> SPIR-V en tiempo de ejecucion con la API en C de shaderc
// (shaderc_shared.dll; libshaderc_shared.so en Android si se incluye). Se
// enlaza a mano: sin la biblioteca el motor arranca igual y solo los shaders
// del usuario dan un error claro (el juego exportado los lleva ya compilados).

#include "CramionFX/vk/ShaderCompiler.h"

#include "CramionFX/core/ContentHash.h"
#include "../core/CacheFolder.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <mutex>

namespace cramion::gfx::shaders {

namespace {

// Lo minimo de shaderc.h (los valores son los de la cabecera del SDK).
using Compiler = void*;
using Options = void*;
using Result = void*;
constexpr int kVertexShader = 0;             // shaderc_vertex_shader
constexpr int kFragmentShader = 1;           // shaderc_fragment_shader
constexpr int kTargetEnvVulkan = 0;          // shaderc_target_env_vulkan
constexpr unsigned kVulkan13 = (1u << 22) | (3u << 12);  // shaderc_env_version_vulkan_1_3
constexpr int kOptimizePerformance = 2;      // shaderc_optimization_level_performance
constexpr int kStatusSuccess = 0;            // shaderc_compilation_status_success

#if defined(_WIN32)
using Library = HMODULE;
void* symbol(Library dll, const char* name) { return reinterpret_cast<void*>(GetProcAddress(dll, name)); }
#else
using Library = void*;
void* symbol(Library dll, const char* name) { return dlsym(dll, name); }
#endif

struct Api {
    Library dll = nullptr;
    Compiler (*compiler_initialize)() = nullptr;
    Options (*options_initialize)() = nullptr;
    void (*options_release)(Options) = nullptr;
    void (*options_set_optimization_level)(Options, int) = nullptr;
    void (*options_set_target_env)(Options, int, unsigned) = nullptr;
    Result (*compile_into_spv)(Compiler, const char*, size_t, int, const char*, const char*, Options) = nullptr;
    int (*result_get_compilation_status)(Result) = nullptr;
    size_t (*result_get_length)(Result) = nullptr;
    const char* (*result_get_bytes)(Result) = nullptr;
    const char* (*result_get_error_message)(Result) = nullptr;
    void (*result_release)(Result) = nullptr;
    Compiler compiler = nullptr;
    std::string failure;
};

template <typename T>
bool bind(Library dll, const char* name, T& out) {
    out = reinterpret_cast<T>(symbol(dll, name));
    return out != nullptr;
}

Api& api() {
    static Api a;
    static std::once_flag once;
    std::call_once(once, [] {
#if defined(_WIN32)
        // Primero junto al ejecutable (lo copia CMake y lo lleva el juego exportado).
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring path(exe);
        path = path.substr(0, path.find_last_of(L"\\/") + 1) + L"shaderc_shared.dll";
        a.dll = LoadLibraryW(path.c_str());
        if (a.dll == nullptr) a.dll = LoadLibraryW(L"shaderc_shared.dll");
        if (a.dll == nullptr) {
            a.failure = "no se encontro shaderc_shared.dll junto al ejecutable (viene con el Vulkan SDK)";
            return;
        }
#else
        a.dll = dlopen("libshaderc_shared.so", RTLD_NOW | RTLD_LOCAL);
#if !defined(__ANDROID__)
        // Linux: la del Vulkan SDK (libshaderc_shared.so) o la de la distribucion
        // (paquete libshaderc1 en Debian/Ubuntu, shaderc en Arch/Fedora).
        for (const char* name : {"libshaderc_shared.so.1", "libshaderc.so.1", "libshaderc.so"}) {
            if (a.dll == nullptr) a.dll = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        }
#endif
        if (a.dll == nullptr) {
#if defined(__ANDROID__)
            a.failure = "sin compilador de shaders en este dispositivo (se usan los ya compilados al exportar)";
#else
            a.failure = "no se encontro libshaderc (instala el paquete libshaderc1 / shaderc o el Vulkan SDK)";
#endif
            return;
        }
#endif
        const bool ok = bind(a.dll, "shaderc_compiler_initialize", a.compiler_initialize) &&
                        bind(a.dll, "shaderc_compile_options_initialize", a.options_initialize) &&
                        bind(a.dll, "shaderc_compile_options_release", a.options_release) &&
                        bind(a.dll, "shaderc_compile_options_set_optimization_level", a.options_set_optimization_level) &&
                        bind(a.dll, "shaderc_compile_options_set_target_env", a.options_set_target_env) &&
                        bind(a.dll, "shaderc_compile_into_spv", a.compile_into_spv) &&
                        bind(a.dll, "shaderc_result_get_compilation_status", a.result_get_compilation_status) &&
                        bind(a.dll, "shaderc_result_get_length", a.result_get_length) &&
                        bind(a.dll, "shaderc_result_get_bytes", a.result_get_bytes) &&
                        bind(a.dll, "shaderc_result_get_error_message", a.result_get_error_message) &&
                        bind(a.dll, "shaderc_result_release", a.result_release);
        if (!ok) {
            a.failure = "shaderc_shared.dll no tiene las funciones esperadas (version distinta)";
            return;
        }
        a.compiler = a.compiler_initialize();
        if (a.compiler == nullptr) a.failure = "shaderc no pudo iniciarse";
    });
    return a;
}

// --- La cache en disco ---

// Subirlo al cambiar las opciones con las que se compila (compileSource) o el formato de
// abajo: los archivos de antes dejan de valer.
constexpr std::uint32_t kCacheVersion = 1;
constexpr std::uint32_t kCacheMagic = 0x56535243;  // "CRSV"
constexpr const char* kCacheExtension = ".crspv";
// Lo que pueden ocupar todos los de una carpeta (cada vez que se guarda un .crshader
// salen otros) y cada cuantos archivos nuevos se mira.
constexpr std::uintmax_t kCacheLimit = 256ull << 20;
constexpr std::uint32_t kTrimEvery = 64;

struct CacheHeader {
    std::uint32_t magic = kCacheMagic;
    std::uint32_t version = kCacheVersion;
    std::uint64_t source = 0;   // otra huella del GLSL: dos distintos no pueden cruzarse
    std::uint64_t content = 0;  // huella del SPIR-V
    std::uint64_t words = 0;
};
static_assert(sizeof(CacheHeader) == 32);

core::CacheFolders& folders() {
    static core::CacheFolders f("CRAMION_SPIRV_CACHE");
    return f;
}

std::atomic<std::uint32_t> g_shipped{0};
std::atomic<std::uint32_t> g_cached{0};
std::atomic<std::uint32_t> g_compiled{0};
std::atomic<std::uint64_t> g_microseconds{0};

std::uint64_t cacheKey(const std::string& source, Stage stage) {
    return core::hashBytes(source.data(), source.size(),
                            (static_cast<std::uint64_t>(kCacheVersion) << 8) | (stage == Stage::Vertex ? 1u : 2u));
}

std::uint64_t sourceCheck(const std::string& source) { return core::hashBytes(source.data(), source.size(), 0x5D1Fu); }

std::uint64_t contentCheck(const std::uint32_t* words, std::size_t count) {
    return core::hashBytes(words, count * sizeof(std::uint32_t), 0x59135u);
}

std::filesystem::path cacheFile(const std::filesystem::path& folder, std::uint64_t key) {
    return core::cacheFileName(folder, key, kCacheExtension);
}

bool readSpirv(const std::filesystem::path& file, const std::string& source, std::vector<std::uint32_t>& spirv) {
    std::vector<std::uint8_t> bytes;
    if (!core::readCacheFile(file, sizeof(CacheHeader), bytes)) return false;
    CacheHeader h;
    std::memcpy(&h, bytes.data(), sizeof(h));
    if (h.magic != kCacheMagic || h.version != kCacheVersion || h.words == 0 ||
        h.words != (bytes.size() - sizeof(h)) / sizeof(std::uint32_t) || h.source != sourceCheck(source)) {
        return false;
    }
    std::vector<std::uint32_t> words(static_cast<std::size_t>(h.words));
    std::memcpy(words.data(), bytes.data() + sizeof(h), words.size() * sizeof(std::uint32_t));
    if (contentCheck(words.data(), words.size()) != h.content) return false;  // danado
    spirv = std::move(words);
    return true;
}

bool writeSpirv(const std::filesystem::path& file, const std::string& source, const std::vector<std::uint32_t>& spirv) {
    CacheHeader h;
    h.source = sourceCheck(source);
    h.content = contentCheck(spirv.data(), spirv.size());
    h.words = spirv.size();
    std::vector<std::uint8_t> bytes(sizeof(h) + spirv.size() * sizeof(std::uint32_t));
    std::memcpy(bytes.data(), &h, sizeof(h));
    std::memcpy(bytes.data() + sizeof(h), spirv.data(), spirv.size() * sizeof(std::uint32_t));
    return core::writeCacheFile(file, bytes);
}

// Lo que dice la cabecera de shaderc: el mismo compilador (constante) lo pueden usar
// varios hilos a la vez; las opciones y el resultado son de cada uno.
bool compileSource(const std::string& source, Stage stage, const std::string& name, std::vector<std::uint32_t>& spirv,
                   std::string& error) {
    Api& a = api();
    if (a.compiler == nullptr) {
        error = a.failure;
        return false;
    }
    Options options = a.options_initialize();
    a.options_set_optimization_level(options, kOptimizePerformance);
    a.options_set_target_env(options, kTargetEnvVulkan, kVulkan13);
    Result result = a.compile_into_spv(a.compiler, source.data(), source.size(),
                                       stage == Stage::Vertex ? kVertexShader : kFragmentShader, name.c_str(), "main",
                                       options);
    a.options_release(options);
    if (result == nullptr) {
        error = "shaderc no devolvio resultado";
        return false;
    }
    const bool ok = a.result_get_compilation_status(result) == kStatusSuccess;
    if (ok) {
        const size_t bytes = a.result_get_length(result);
        spirv.resize(bytes / 4);
        std::memcpy(spirv.data(), a.result_get_bytes(result), spirv.size() * 4);
        error.clear();
    } else {
        const char* message = a.result_get_error_message(result);
        error = message != nullptr ? message : "error desconocido";
    }
    a.result_release(result);
    return ok;
}

}  // namespace

bool compilerAvailable() { return api().compiler != nullptr; }

void setSpirvCacheFolder(const std::filesystem::path& folder) { folders().setOwn(folder); }

void setShippedSpirvFolder(const std::filesystem::path& folder) { folders().setShipped(folder); }

SpirvCacheStats spirvCacheStats() {
    SpirvCacheStats s;
    s.shipped = g_shipped.load();
    s.cached = g_cached.load();
    s.compiled = g_compiled.load();
    s.seconds = static_cast<float>(g_microseconds.load()) * 1e-6f;
    return s;
}

bool compile(const std::string& source, Stage stage, const std::string& name, std::vector<std::uint32_t>& spirv,
             std::string& error) {
    const std::filesystem::path shipped = folders().shipped();
    const std::filesystem::path own = folders().own();
    const std::uint64_t key = shipped.empty() && own.empty() ? 0 : cacheKey(source, stage);
    if (!shipped.empty() && readSpirv(cacheFile(shipped, key), source, spirv)) {
        ++g_shipped;
        error.clear();
        return true;
    }
    const std::filesystem::path file = own.empty() ? std::filesystem::path() : cacheFile(own, key);
    if (!file.empty() && readSpirv(file, source, spirv)) {
        ++g_cached;
        core::touchCacheFile(file);
        error.clear();
        return true;
    }
    const auto start = std::chrono::steady_clock::now();
    if (!compileSource(source, stage, name, spirv, error)) return false;
    ++g_compiled;
    g_microseconds += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
    if (!file.empty() && writeSpirv(file, source, spirv)) {
        static std::atomic<std::uint32_t> written{0};
        if (written++ % kTrimEvery == 0) core::trimCacheFolder(own, kCacheExtension, kCacheLimit, file);
    }
    return true;
}

bool shipSpirv(const std::string& source, Stage stage, const std::string& name, const std::filesystem::path& folder,
               std::filesystem::path& file, std::string& error) {
    std::vector<std::uint32_t> spirv;
    if (!compile(source, stage, name, spirv, error)) return false;
    file = cacheFile(folder, cacheKey(source, stage));
    if (writeSpirv(file, source, spirv)) return true;
    error = "no se pudo escribir el SPIR-V de " + name;
    return false;
}

}  // namespace cramion::gfx::shaders
