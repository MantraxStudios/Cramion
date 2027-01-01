#include "CramionFX/vk/VulkanShader.h"
#include <CramionFX/core/Vfs.h>

#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDevice.h"

#if defined(_WIN32)
#include <windows.h>
#endif

#include <cstdint>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace cramion::gfx::shaders {

namespace {
std::filesystem::path& directoryOverride() {
    static std::filesystem::path folder;
    return folder;
}
}  // namespace

void setDirectory(const std::filesystem::path& folder) { directoryOverride() = folder; }

std::filesystem::path directory() {
    if (!directoryOverride().empty()) return directoryOverride();
#if defined(__ANDROID__)
    // Sin setDirectory: el player de Android los saca del APK a su carpeta.
    throw std::runtime_error("Carpeta de shaders sin configurar (shaders::setDirectory).");
#elif defined(__linux__)
    // Linux: junto al ejecutable (/proc/self/exe).
    std::error_code error;
    const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error) throw std::runtime_error("No se pudo obtener la ruta del ejecutable.");
    return exe.parent_path() / "shaders";
#else
    // Se resuelve desde la ruta del ejecutable para que funcione sea cual sea
    // el directorio de trabajo desde el que se lance.
    std::wstring buffer(MAX_PATH, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));

    while (length == buffer.size()) {  // Ruta mas larga que el buffer: ampliar.
        buffer.resize(buffer.size() * 2);
        length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    }

    if (length == 0) {
        throw std::runtime_error("No se pudo obtener la ruta del ejecutable.");
    }

    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path() / "shaders";
#endif
}

std::vector<std::uint32_t> readCode(const std::string& file_name) {
    // Modo compatible (moviles, GPU antiguas): la version de shaders/compat
    // (SPIR-V 1.0, sin demote, con los recursos de CRAMION_COMPAT) si existe.
    std::filesystem::path path = directory() / file_name;
    if (compat::lite()) {
        const std::filesystem::path lite = directory() / "compat" / file_name;
        std::error_code error;
        if (vfs::exists(lite, error)) path = lite;
    }

    vfs::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error("No se pudo abrir el shader: " + path.string() +
                                 "\nCompila el objetivo 'shaders' o reconfigura CMake.");
    }

    const auto size = static_cast<std::streamsize>(file.tellg());
    if (size <= 0 || (size % 4) != 0) {
        throw std::runtime_error("SPIR-V invalido (tamano no multiplo de 4): " + path.string());
    }

    std::vector<std::uint32_t> code(static_cast<std::size_t>(size) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), size);

    if (!file) {
        throw std::runtime_error("Error leyendo el shader: " + path.string());
    }
    return code;
}

vk::raii::ShaderModule loadModule(const VulkanDevice& device, const std::string& file_name) {
    if (PipelineBatch* batch = PipelineBatch::current()) return batch->loadModule(file_name);
    const std::vector<std::uint32_t> code = readCode(file_name);
    vk::ShaderModuleCreateInfo create_info{};
    create_info.setCode(code);

    vk::raii::ShaderModule module(device.handle(), create_info);
    // El nombre del archivo, para RenderDoc/Nsight/validacion (nada sin ella).
    nameModule(device, *module, file_name);
    return module;
}

namespace {

// Modulo -> nombre (solo con VK_EXT_debug_utils). Un handle que se reutiliza
// tras destruir su modulo se sobrescribe al nombrar el nuevo.
std::mutex g_module_names_mutex;
std::unordered_map<std::uint64_t, std::string> g_module_names;

std::uint64_t moduleKey(vk::ShaderModule module) {
    return (std::uint64_t)(static_cast<VkShaderModule>(module));
}

}  // namespace

void nameModule(const VulkanDevice& device, vk::ShaderModule module, const std::string& name) {
    if (!device.debugLabelsEnabled() || !module) return;
    device.setObjectName(module, name.c_str());
    const std::lock_guard<std::mutex> lock(g_module_names_mutex);
    g_module_names[moduleKey(module)] = name;
}

std::string moduleName(vk::ShaderModule module) {
    const std::lock_guard<std::mutex> lock(g_module_names_mutex);
    const auto it = g_module_names.find(moduleKey(module));
    return it != g_module_names.end() ? it->second : std::string();
}

}  // namespace cramion::gfx::shaders
