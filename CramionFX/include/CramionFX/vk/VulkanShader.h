#ifndef CRAMION_VK_VULKAN_SHADER_H
#define CRAMION_VK_VULKAN_SHADER_H

#include "CramionFX/vk/VulkanCommon.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Carga de modulos SPIR-V ya compilados.
//
// Los .spv los genera CMake con glslc a partir de shaders/*.vert|frag y los
// deja en la carpeta "shaders" junto al ejecutable.
namespace shaders {

// Carpeta de shaders junto al ejecutable, resuelta en tiempo de ejecucion.
std::filesystem::path directory();
// Otra carpeta (Android: donde el player saca los .spv del APK).
void setDirectory(const std::filesystem::path& folder);

// El SPIR-V de <directory()>/<file_name> (en el modo compatible, la version ligera).
std::vector<std::uint32_t> readCode(const std::string& file_name);
// Carga <directory()>/<file_name> como modulo de shader.
vk::raii::ShaderModule loadModule(const VulkanDevice& device, const std::string& file_name);

// Nombres de depuracion de los modulos (VK_EXT_debug_utils: RenderDoc, Nsight,
// la validacion). loadModule pone el del archivo; nameModule, el de uno creado
// aparte (el SPIR-V de un .crshader). compat::makeGraphicsPipeline nombra con
// ellos las pipelines sin nombre propio ("skinned.vert + skinned.frag"). Solo
// se guardan con la extension activa (VulkanDevice::debugLabelsEnabled).
void nameModule(const VulkanDevice& device, vk::ShaderModule module, const std::string& name);
// El nombre guardado de un modulo ("" si no se conoce).
std::string moduleName(vk::ShaderModule module);

}  // namespace shaders

}  // namespace cramion::gfx

#endif  // CRAMION_VK_VULKAN_SHADER_H
