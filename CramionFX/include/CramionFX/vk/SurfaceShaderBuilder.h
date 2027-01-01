#pragma once

// Los pipelines de un shader de superficie del usuario (.crshader), creados en cualquier
// hilo. El driver puede tardar decenas de milisegundos con cada uno la primera vez: en el
// hilo principal era un tiron cada vez que entraba en la escena un material nuevo.

#include <vulkan/vulkan_raii.hpp>

#include <array>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cramion::gfx {

class SkinnedPass;
class VulkanDevice;

struct SurfacePipelines {
    vk::raii::Pipeline main{nullptr};                             // G-buffer o, transparente, la pasada del vidrio
    std::array<vk::raii::Pipeline, 2> shadows{nullptr, nullptr};  // con vertex(): la del sol y la de las luces locales
};

struct SurfaceShaderCode {
    const std::vector<std::uint32_t>& vertex;  // SPIR-V
    const std::vector<std::uint32_t>& fragment;
    const std::vector<std::uint32_t>& shadow_vertex;  // vacio: la sombra estandar
    bool transparent = false;
};

// (Lanza si no se pueden crear.)
SurfacePipelines makeSurfacePipelines(const VulkanDevice& device, const SkinnedPass& pass, const SurfaceShaderCode& code);

// La comparten el renderizador y los trabajos que crean pipelines: al cerrarse el
// renderizador espera a los que esten en marcha y vacia los que nadie recogio.
class SurfaceShaderBuilder {
public:
    SurfaceShaderBuilder(const VulkanDevice& device, const SkinnedPass& pass) : device_(device), pass_(pass) {}

    // Desde cualquier hilo. Nulo (con `error`) si no se pudo o el renderizador ya se cerro.
    std::shared_ptr<SurfacePipelines> build(const SurfaceShaderCode& code, std::string* error);
    // Hilo principal, antes de destruir la pasada y el dispositivo.
    void close();

private:
    const VulkanDevice& device_;
    const SkinnedPass& pass_;
    std::mutex mutex_;
    std::condition_variable done_;
    std::vector<std::weak_ptr<SurfacePipelines>> made_;
    int building_ = 0;
    bool closed_ = false;
};

}  // namespace cramion::gfx
