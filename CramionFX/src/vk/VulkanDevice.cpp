#include "CramionFX/vk/VulkanDevice.h"

#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/VulkanDeviceUpload.h"
#include "CramionFX/vk/VulkanInstance.h"
#include "CramionFX/vk/VulkanSurface.h"

#include <vk_mem_alloc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <string_view>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

namespace cramion::gfx {
namespace {

// Extensiones que el dispositivo logico necesita para presentar en pantalla.
constexpr std::array<const char*, 1> kRequiredDeviceExtensions = {
    vk::KHRSwapchainExtensionName,
};

// Trazado de rayos (opcionales: se activan si la GPU las tiene todas).
constexpr std::array<const char*, 3> kRayTracingExtensions = {
    vk::KHRAccelerationStructureExtensionName,
    vk::KHRRayQueryExtensionName,
    vk::KHRDeferredHostOperationsExtensionName,
};

bool hasExtension(const std::vector<vk::ExtensionProperties>& available, const char* name) {
    return std::any_of(available.begin(), available.end(), [&](const vk::ExtensionProperties& p) {
        return std::strcmp(p.extensionName.data(), name) == 0;
    });
}

// Version de la instancia (la del loader): con una instancia 1.0/1.1 no se
// pueden usar funciones de 1.3 aunque la GPU las tenga.
std::uint32_t g_instance_api = VK_API_VERSION_1_4;

// Modo compatible forzado (pruebas en PC del camino de los moviles):
// CRAMION_VK_COMPAT=1.
bool compatForced() {
    const char* value = std::getenv("CRAMION_VK_COMPAT");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}

// Lo que el camino de escritorio necesita del dispositivo. Sin todo esto (la
// mayoria de los moviles, GPU de PC antiguas con drivers 1.0-1.2), modo
// compatible (VulkanCompat.h). `reason` dice que falta.
bool fullPathSupported(const vk::raii::PhysicalDevice& candidate, const char** reason) {
    const auto properties = candidate.getProperties();
    const auto& limits = properties.limits;
    const auto fail = [&](const char* why) {
        if (reason != nullptr) *reason = why;
        return false;
    };
#if defined(__ANDROID__)
    // En los moviles, siempre: descriptores dentro de los minimos, sin
    // comandos indirectos generados en la GPU (firstInstance da problemas en
    // varios drivers de Adreno) y el G-buffer ligero.
    (void)limits;
    return fail("GPU de movil");
#else
    if (compatForced()) return fail("forzado con CRAMION_VK_COMPAT");
    if (std::min(properties.apiVersion, g_instance_api) < VK_API_VERSION_1_3) return fail("Vulkan anterior a 1.3");
    const auto chain = candidate.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                                              vk::PhysicalDeviceVulkan13Features>();
    const auto& features = chain.template get<vk::PhysicalDeviceFeatures2>().features;
    const auto& features13 = chain.template get<vk::PhysicalDeviceVulkan13Features>();
    if (!features13.dynamicRendering || !features13.synchronization2 || !features13.shaderDemoteToHelperInvocation) {
        return fail("sin dynamic rendering, synchronization2 o demote");
    }
    if (!features.drawIndirectFirstInstance) return fail("sin drawIndirectFirstInstance");
    // Lo que usan los shaders de escritorio (texturas de los decals, la
    // iluminacion con todos sus mapas, el culling en GPU, el G-buffer).
    if (limits.maxPerStageDescriptorSamplers < 48 || limits.maxPerStageDescriptorSampledImages < 48) {
        return fail("pocas texturas por shader");
    }
    if (limits.maxPerStageDescriptorStorageBuffers < 8) return fail("pocos storage buffers por shader");
    if (limits.maxColorAttachments < 5) return fail("menos de 5 destinos de color");
    if (limits.maxComputeWorkGroupInvocations < 256) return fail("grupos de computo pequenos");
    return true;
#endif
}

}  // namespace

void VulkanDevice::initialize(const VulkanInstance& instance, const VulkanSurface& surface, VkPhysicalDevice required,
                              const std::vector<std::string>& extra_extensions,
                              const std::vector<std::string>& optional_extensions) {
    extra_extensions_ = extra_extensions;
    optional_extensions_ = optional_extensions;
    g_instance_api = instance.apiVersion();
    // Las etiquetas de debug utils solo existen si la instancia trae la
    // extension (la pide con la validacion o con CRAMION_VK_DEBUG_NAMES=1).
    debug_labels_enabled_ = instance.validationEnabled() || instance.debugUtilsEnabled();
    pickPhysicalDevice(instance, surface, required);
    queue_families_ = findQueueFamilies(physical_device_, surface.handle());
    createLogicalDevice();
    selectDepthFormat();
    createAllocator(instance);
}

bool VulkanDevice::extensionAvailable(const std::string& name) const {
    return hasExtension(physical_device_.enumerateDeviceExtensionProperties(), name.c_str());
}

// -----------------------------------------------------------------------------
// Dispositivo fisico
// -----------------------------------------------------------------------------

void VulkanDevice::pickPhysicalDevice(const VulkanInstance& instance, const VulkanSurface& surface, VkPhysicalDevice required) {
    vk::raii::PhysicalDevices candidates(instance.handle());
    if (candidates.empty()) {
        throw std::runtime_error("No se encontro ninguna GPU compatible con Vulkan.");
    }

    // Se ordenan por puntuacion y se toma la mejor valida.
    std::multimap<std::uint32_t, const vk::raii::PhysicalDevice*> ranked;
    for (const auto& candidate : candidates) {
        std::uint32_t score = rateDevice(candidate, surface.handle());
        // OpenXR: la GPU del casco gana a todas (si vale).
        if (score > 0 && required != VK_NULL_HANDLE && static_cast<VkPhysicalDevice>(*candidate) == required) {
            score += 1000000000u;
        }
        if (score > 0) {
            ranked.emplace(score, &candidate);
        }
    }

    if (ranked.empty()) {
        // Por que no vale cada una (en el log: para saber que le falta a un movil).
        for (const auto& candidate : candidates) {
            const auto p = candidate.getProperties();
            std::cerr << "[Vulkan] " << p.deviceName.data() << ": API " << VK_API_VERSION_MAJOR(p.apiVersion) << '.'
                      << VK_API_VERSION_MINOR(p.apiVersion) << '.' << VK_API_VERSION_PATCH(p.apiVersion) << ", driver "
                      << p.driverVersion << "\n";
            const auto available = candidate.enumerateDeviceExtensionProperties();
            for (const char* required : kRequiredDeviceExtensions) {
                if (!hasExtension(available, required)) std::cerr << "[Vulkan]   falta la extension " << required << "\n";
            }
            for (const char* optional : {"VK_KHR_dynamic_rendering", "VK_KHR_synchronization2", "VK_KHR_draw_indirect_count",
                                         "VK_EXT_shader_demote_to_helper_invocation", "VK_KHR_create_renderpass2",
                                         "VK_KHR_depth_stencil_resolve", "VK_KHR_buffer_device_address",
                                         "VK_EXT_descriptor_indexing", "VK_KHR_maintenance4", "VK_KHR_format_feature_flags2"}) {
                std::cerr << "[Vulkan]   " << optional << ": " << (hasExtension(available, optional) ? "si" : "no") << "\n";
            }
            const auto chain = candidate.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                                                      vk::PhysicalDeviceVulkan13Features>();
            const auto& f = chain.template get<vk::PhysicalDeviceFeatures2>().features;
            const auto& f12 = chain.template get<vk::PhysicalDeviceVulkan12Features>();
            const auto& f13 = chain.template get<vk::PhysicalDeviceVulkan13Features>();
            std::cerr << "[Vulkan]   dynamicRendering " << f13.dynamicRendering << " synchronization2 " << f13.synchronization2
                      << " demote " << f13.shaderDemoteToHelperInvocation << " drawIndirectCount " << f12.drawIndirectCount
                      << " multiDrawIndirect " << f.multiDrawIndirect << " drawIndirectFirstInstance "
                      << f.drawIndirectFirstInstance << " depthClamp " << f.depthClamp << " textureCompressionBC "
                      << f.textureCompressionBC << " ETC2 " << f.textureCompressionETC2 << " ASTC " << f.textureCompressionASTC_LDR
                      << " geometryShader " << f.geometryShader << " shaderStorageImageExtendedFormats "
                      << f.shaderStorageImageExtendedFormats << " independentBlend " << f.independentBlend
                      << " samplerAnisotropy " << f.samplerAnisotropy << " imageCubeArray " << f.imageCubeArray
                      << " fragmentStoresAndAtomics " << f.fragmentStoresAndAtomics << "\n";
            std::cerr << "[Vulkan]   limites: maxImage2D " << p.limits.maxImageDimension2D << " maxPushConstants "
                      << p.limits.maxPushConstantsSize << " maxBoundDescriptorSets " << p.limits.maxBoundDescriptorSets
                      << " maxPerStageSamplers " << p.limits.maxPerStageDescriptorSamplers << " maxPerStageSampledImages "
                      << p.limits.maxPerStageDescriptorSampledImages << " maxPerStageStorageImages "
                      << p.limits.maxPerStageDescriptorStorageImages << " maxColorAttachments " << p.limits.maxColorAttachments
                      << " maxComputeSharedMemory " << p.limits.maxComputeSharedMemorySize << "\n";
        }
        throw std::runtime_error(
            "Ninguna GPU cumple los requisitos (Vulkan, VK_KHR_swapchain y una cola de graficos y computo que "
            "presente en la ventana).");
    }

    physical_device_ = *ranked.rbegin()->second;

    const auto properties = physical_device_.getProperties();
    device_name_ = properties.deviceName.data();
    // La que se puede usar de verdad: la menor entre la GPU y la instancia.
    api_version_ = std::min(properties.apiVersion, g_instance_api);

    std::cout << "[Vulkan] GPU seleccionada: " << device_name_ << " (API "
              << VK_API_VERSION_MAJOR(api_version_) << '.' << VK_API_VERSION_MINOR(api_version_)
              << '.' << VK_API_VERSION_PATCH(api_version_) << ")\n";
}

std::uint32_t VulkanDevice::rateDevice(const vk::raii::PhysicalDevice& candidate,
                                       const vk::raii::SurfaceKHR& surface) {
    const auto properties = candidate.getProperties();

    // Cualquier Vulkan sirve: sin lo del camino de escritorio (1.3, dynamic
    // rendering, limites altos) se usa el modo compatible (VulkanCompat.h).
    if (properties.apiVersion < kMinimumApiVersion) {
        return 0;
    }
    if (!supportsRequiredExtensions(candidate)) {
        return 0;
    }
    if (!findQueueFamilies(candidate, surface).isComplete()) {
        return 0;
    }
    if (candidate.getSurfaceFormatsKHR(*surface).empty() ||
        candidate.getSurfacePresentModesKHR(*surface).empty()) {
        return 0;
    }

    // Preferencia: GPU dedicada sobre integrada; a igualdad, la que admita
    // texturas mas grandes.
    std::uint32_t score = 1;
    switch (properties.deviceType) {
        case vk::PhysicalDeviceType::eDiscreteGpu:
            score += 100000;
            break;
        case vk::PhysicalDeviceType::eIntegratedGpu:
            score += 50000;
            break;
        default:
            break;
    }
    score += properties.limits.maxImageDimension2D;
    // A igualdad de tipo, la que puede ir por el camino completo.
    if (fullPathSupported(candidate, nullptr)) score += 30000;
    return score;
}

bool VulkanDevice::supportsRequiredExtensions(const vk::raii::PhysicalDevice& candidate) {
    const auto available = candidate.enumerateDeviceExtensionProperties();

    return std::all_of(
        kRequiredDeviceExtensions.begin(), kRequiredDeviceExtensions.end(),
        [&](const char* required) {
            return std::any_of(available.begin(), available.end(),
                               [&](const vk::ExtensionProperties& property) {
                                   return std::strcmp(property.extensionName.data(), required) == 0;
                               });
        });
}

bool VulkanDevice::supportsRayTracing(const vk::raii::PhysicalDevice& candidate) {
    const auto available = candidate.enumerateDeviceExtensionProperties();
    for (const char* extension : kRayTracingExtensions) {
        if (!hasExtension(available, extension)) {
            return false;
        }
    }
    const auto chain =
        candidate.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                               vk::PhysicalDeviceAccelerationStructureFeaturesKHR,
                               vk::PhysicalDeviceRayQueryFeaturesKHR>();
    const auto& features12 = chain.template get<vk::PhysicalDeviceVulkan12Features>();
    return chain.template get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>()
               .accelerationStructure &&
           chain.template get<vk::PhysicalDeviceRayQueryFeaturesKHR>().rayQuery &&
           features12.bufferDeviceAddress && features12.runtimeDescriptorArray &&
           features12.shaderSampledImageArrayNonUniformIndexing &&
           features12.shaderStorageBufferArrayNonUniformIndexing && features12.descriptorBindingPartiallyBound;
}

QueueFamilyIndices VulkanDevice::findQueueFamilies(const vk::raii::PhysicalDevice& candidate,
                                                   const vk::raii::SurfaceKHR& surface) {
    QueueFamilyIndices indices{};
    const auto families = candidate.getQueueFamilyProperties();

    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(families.size()); ++i) {
        // La cola grafica tambien lanza los compute shaders (auto-exposicion):
        // se exigen ambas capacidades en la misma familia.
        const vk::QueueFlags required = vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute;
        const bool graphics = (families[i].queueFlags & required) == required;
        const bool present = candidate.getSurfaceSupportKHR(i, *surface) == VK_TRUE;

        // Lo ideal es una unica familia que haga ambas cosas: menos sincronizacion.
        if (graphics && present) {
            indices.graphics = i;
            indices.present = i;
            break;
        }
        if (graphics && indices.graphics == UINT32_MAX) {
            indices.graphics = i;
        }
        if (present && indices.present == UINT32_MAX) {
            indices.present = i;
        }
    }

    return indices;
}

// -----------------------------------------------------------------------------
// Dispositivo logico
// -----------------------------------------------------------------------------

void VulkanDevice::createLogicalDevice() {
    if (!queue_families_.isComplete()) {
        throw std::runtime_error("La GPU seleccionada no expone las familias de colas necesarias.");
    }
    limits_ = physical_device_.getProperties().limits;
    {
        const vk::PhysicalDeviceFeatures base = physical_device_.getFeatures();
        texture_compression_astc_supported_ = base.textureCompressionASTC_LDR == VK_TRUE;
        texture_compression_etc2_supported_ = base.textureCompressionETC2 == VK_TRUE;
    }
    // Sin lo del camino de escritorio: modo compatible.
    const char* reason = "";
    if (!fullPathSupported(physical_device_, &reason)) {
        createCompatLogicalDevice(reason);
        return;
    }
    compat_mode_ = false;
    compat_reason_.clear();

    // Cola de transferencia dedicada (subidas por lotes, UploadBatch): solo en
    // el camino completo (las barreras de propiedad van con synchronization2).
    transfer_family_ = findTransferFamily(physical_device_, queue_families_.graphics, queue_families_.present);

    // Una DeviceQueueCreateInfo por familia distinta.
    std::set<std::uint32_t> unique_families = {queue_families_.graphics, queue_families_.present};
    if (transfer_family_ != UINT32_MAX) unique_families.insert(transfer_family_);
    const float priority = 1.0f;

    std::vector<vk::DeviceQueueCreateInfo> queue_infos;
    queue_infos.reserve(unique_families.size());
    for (const std::uint32_t family : unique_families) {
        vk::DeviceQueueCreateInfo info{};
        info.queueFamilyIndex = family;
        info.queueCount = 1;
        info.pQueuePriorities = &priority;
        queue_infos.push_back(info);
    }

    // Caracteristicas de Vulkan 1.3 encadenadas al DeviceCreateInfo.
    vk::StructureChain<vk::DeviceCreateInfo, vk::PhysicalDeviceFeatures2,
                       vk::PhysicalDeviceVulkan12Features, vk::PhysicalDeviceVulkan13Features,
                       vk::PhysicalDeviceAccelerationStructureFeaturesKHR,
                       vk::PhysicalDeviceRayQueryFeaturesKHR, vk::PhysicalDeviceOpacityMicromapFeaturesEXT,
                       vk::PhysicalDeviceRayTracingPipelineFeaturesKHR,
                       vk::PhysicalDeviceRayTracingInvocationReorderFeaturesEXT, vk::PhysicalDeviceMeshShaderFeaturesEXT,
                       vk::PhysicalDeviceFaultFeaturesEXT>
        chain{};

    ray_tracing_supported_ = supportsRayTracing(physical_device_);
    std::vector<const char*> extensions(kRequiredDeviceExtensions.begin(),
                                        kRequiredDeviceExtensions.end());
    if (ray_tracing_supported_) {
        extensions.insert(extensions.end(), kRayTracingExtensions.begin(),
                          kRayTracingExtensions.end());
        chain.get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>().accelerationStructure =
            VK_TRUE;
        chain.get<vk::PhysicalDeviceRayQueryFeaturesKHR>().rayQuery = VK_TRUE;
    } else {
        // Sin las extensiones sus estructuras no pueden ir en la cadena.
        chain.unlink<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>();
        chain.unlink<vk::PhysicalDeviceRayQueryFeaturesKHR>();
    }

    // --- Extras de la generacion actual de GPUs (todos opcionales) ---
    {
        const auto available = physical_device_.enumerateDeviceExtensionProperties();
        const auto features =
            physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceOpacityMicromapFeaturesEXT,
                                          vk::PhysicalDeviceRayTracingPipelineFeaturesKHR,
                                          vk::PhysicalDeviceRayTracingInvocationReorderFeaturesEXT,
                                          vk::PhysicalDeviceMeshShaderFeaturesEXT>();
        // Opacity micromaps: el alfa del follaje horneado en las BLAS (el
        // hardware se salta el shader en lo que es opaco o transparente seguro).
        opacity_micromap_supported_ =
            ray_tracing_supported_ && hasExtension(available, vk::EXTOpacityMicromapExtensionName) &&
            features.get<vk::PhysicalDeviceOpacityMicromapFeaturesEXT>().micromap;
        // Pipeline de ray tracing + Shader Execution Reordering (path tracing).
        ray_tracing_pipeline_supported_ =
            ray_tracing_supported_ && hasExtension(available, vk::KHRRayTracingPipelineExtensionName) &&
            features.get<vk::PhysicalDeviceRayTracingPipelineFeaturesKHR>().rayTracingPipeline;
        invocation_reorder_supported_ =
            ray_tracing_pipeline_supported_ &&
            hasExtension(available, vk::EXTRayTracingInvocationReorderExtensionName) &&
            features.get<vk::PhysicalDeviceRayTracingInvocationReorderFeaturesEXT>().rayTracingInvocationReorder;
        // Mesh shaders (task + mesh): meshlets con culling en la GPU.
        mesh_shader_supported_ = hasExtension(available, vk::EXTMeshShaderExtensionName) &&
                                 features.get<vk::PhysicalDeviceMeshShaderFeaturesEXT>().meshShader &&
                                 features.get<vk::PhysicalDeviceMeshShaderFeaturesEXT>().taskShader;
    }
    if (opacity_micromap_supported_) {
        extensions.push_back(vk::EXTOpacityMicromapExtensionName);
        chain.get<vk::PhysicalDeviceOpacityMicromapFeaturesEXT>().micromap = VK_TRUE;
    } else {
        chain.unlink<vk::PhysicalDeviceOpacityMicromapFeaturesEXT>();
    }
    if (ray_tracing_pipeline_supported_) {
        extensions.push_back(vk::KHRRayTracingPipelineExtensionName);
        chain.get<vk::PhysicalDeviceRayTracingPipelineFeaturesKHR>().rayTracingPipeline = VK_TRUE;
    } else {
        chain.unlink<vk::PhysicalDeviceRayTracingPipelineFeaturesKHR>();
    }
    if (invocation_reorder_supported_) {
        extensions.push_back(vk::EXTRayTracingInvocationReorderExtensionName);
        chain.get<vk::PhysicalDeviceRayTracingInvocationReorderFeaturesEXT>().rayTracingInvocationReorder = VK_TRUE;
    } else {
        chain.unlink<vk::PhysicalDeviceRayTracingInvocationReorderFeaturesEXT>();
    }
    if (mesh_shader_supported_) {
        extensions.push_back(vk::EXTMeshShaderExtensionName);
        chain.get<vk::PhysicalDeviceMeshShaderFeaturesEXT>().meshShader = VK_TRUE;
        chain.get<vk::PhysicalDeviceMeshShaderFeaturesEXT>().taskShader = VK_TRUE;
    } else {
        chain.unlink<vk::PhysicalDeviceMeshShaderFeaturesEXT>();
    }
    std::cout << "[Vulkan] Micromaps de opacidad: " << (opacity_micromap_supported_ ? "si" : "no")
              << ", pipeline de rayos: " << (ray_tracing_pipeline_supported_ ? "si" : "no")
              << ", SER: " << (invocation_reorder_supported_ ? "si" : "no")
              << ", mesh shaders: " << (mesh_shader_supported_ ? "si" : "no") << "\n";

    // Opcional: cuanta VRAM se usa de verdad (diagnostico y presupuesto).
    for (const vk::ExtensionProperties& extension : physical_device_.enumerateDeviceExtensionProperties()) {
        if (std::string_view(extension.extensionName.data()) == VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) {
            memory_budget_supported_ = true;
            extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
            break;
        }
    }
    // Diagnostico (CRAMION_GPU_CHECKPOINTS=1): en que pase iba la GPU cuando
    // se perdio el dispositivo (ErrorDeviceLost no da mas pistas).
    // GPU-DIAG: tambien solas si este PC tuvo una perdida del dispositivo hace
    // menos de 7 dias (hay un DeviceLost-*.txt reciente en Cramion/Crashes):
    // el siguiente cuelgue ya dice en que pase iba. CRAMION_GPU_CHECKPOINTS=0
    // las apaga siempre. Coste: una marca por pase (despreciable).
    const char* checkpoints_env = std::getenv("CRAMION_GPU_CHECKPOINTS");
    bool want_checkpoints = checkpoints_env != nullptr && std::string_view(checkpoints_env) != "0";
    if (checkpoints_env == nullptr) {
        try {
            const char* local = std::getenv("LOCALAPPDATA");
            const std::filesystem::path folder =
                (local != nullptr && *local != '\0') ? std::filesystem::path(local) / "Cramion" / "Crashes"
                                                     : std::filesystem::path{};
            std::error_code error;
            if (!folder.empty() && std::filesystem::is_directory(folder, error)) {
                const auto now = std::filesystem::file_time_type::clock::now();
                for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
                    const std::string name = entry.path().filename().string();
                    if (name.rfind("DeviceLost-", 0) != 0) continue;
                    const auto when = entry.last_write_time(error);
                    if (!error && now - when < std::chrono::hours(24 * 7)) {
                        want_checkpoints = true;
                        break;
                    }
                }
            }
        } catch (const std::exception&) {
        }
    }
    if (want_checkpoints) {
        for (const vk::ExtensionProperties& extension : physical_device_.enumerateDeviceExtensionProperties()) {
            if (std::string_view(extension.extensionName.data()) == VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME) {
                checkpoints_enabled_ = true;
                extensions.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
                std::cout << "[Vulkan] Marcas de diagnostico de la GPU (VK_NV_device_diagnostic_checkpoints)\n";
                break;
            }
        }
    }
    // VK_EXT_device_fault: que fallo cuando se pierde el dispositivo. Sin coste
    // por frame, asi que siempre que la GPU lo tenga (sin el binario del
    // fabricante: deviceFaultVendorBinary pide memoria y no lo lee nadie).
    {
        const auto available = physical_device_.enumerateDeviceExtensionProperties();
        device_fault_enabled_ = false;
        if (hasExtension(available, VK_EXT_DEVICE_FAULT_EXTENSION_NAME)) {
            const auto fault = physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceFaultFeaturesEXT>();
            device_fault_enabled_ = fault.get<vk::PhysicalDeviceFaultFeaturesEXT>().deviceFault == VK_TRUE;
        }
        if (device_fault_enabled_) {
            extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
            chain.get<vk::PhysicalDeviceFaultFeaturesEXT>().deviceFault = VK_TRUE;
            chain.get<vk::PhysicalDeviceFaultFeaturesEXT>().deviceFaultVendorBinary = VK_FALSE;
            std::cout << "[Vulkan] Diagnostico de fallos de la GPU (VK_EXT_device_fault)\n";
        } else {
            chain.unlink<vk::PhysicalDeviceFaultFeaturesEXT>();
        }
    }

    auto& create_info = chain.get<vk::DeviceCreateInfo>();
    create_info.setQueueCreateInfos(queue_infos);
    // Las que pide OpenXR (si la GPU las tiene).
    {
        const auto available = physical_device_.enumerateDeviceExtensionProperties();
        for (const std::string& name : extra_extensions_) {
            if (!hasExtension(available, name.c_str())) {
                std::cerr << "[Vulkan] OpenXR pide " << name << " y la GPU no la tiene\n";
                continue;
            }
            if (std::none_of(extensions.begin(), extensions.end(), [&](const char* e) { return name == e; })) {
                extensions.push_back(name.c_str());
            }
        }
        for (const std::string& name : optional_extensions_) {
            if (hasExtension(available, name.c_str()) &&
                std::none_of(extensions.begin(), extensions.end(), [&](const char* e) { return name == e; })) {
                extensions.push_back(name.c_str());
            }
        }
    }
    create_info.setPEnabledExtensionNames(extensions);
    enabled_extensions_.assign(extensions.begin(), extensions.end());

    auto& features13 = chain.get<vk::PhysicalDeviceVulkan13Features>();
    features13.dynamicRendering = VK_TRUE;
    features13.synchronization2 = VK_TRUE;
    // Con --target-env=vulkan1.3, glslc traduce `discard` a
    // OpDemoteToHelperInvocation (lo usa el recorte por alfa de los modelos).
    features13.shaderDemoteToHelperInvocation = VK_TRUE;
    // Los task/mesh shaders (glslc) declaran el tamano de grupo con
    // LocalSizeId, que pide maintenance4 (obligatorio en Vulkan 1.3).
    features13.maintenance4 = VK_TRUE;

    // Culling en GPU: vkCmdDrawIndexedIndirectCount con varios comandos, si
    // la GPU lo tiene (si no, un comando por llamada).
    {
        const auto available = physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features>();
        indirect_count_supported_ = available.get<vk::PhysicalDeviceVulkan12Features>().drawIndirectCount &&
                                    available.get<vk::PhysicalDeviceFeatures2>().features.multiDrawIndirect;
    }
    auto& features12 = chain.get<vk::PhysicalDeviceVulkan12Features>();
    features12.drawIndirectCount = indirect_count_supported_ ? VK_TRUE : VK_FALSE;
    // Layouts de solo profundidad (DEPTH_ATTACHMENT_OPTIMAL...): obligatorios
    // en Vulkan 1.3, pero hay que pedirlos.
    features12.separateDepthStencilLayouts = VK_TRUE;
    // Semaforos de linea de tiempo (obligatorios desde Vulkan 1.2): SteamVR
    // los pide (VK_KHR_timeline_semaphore) para sincronizarse con el casco.
    features12.timelineSemaphore = physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features>()
                                       .get<vk::PhysicalDeviceVulkan12Features>()
                                       .timelineSemaphore;
    if (!indirect_count_supported_) {
        std::cout << "[Vulkan] Sin drawIndirectCount/multiDrawIndirect (GPU de movil): dibujo indirecto comando a comando\n";
    }
    if (ray_tracing_supported_) {
        // Estructuras de aceleracion (direcciones de buffer) y texturas de
        // todos los materiales indexadas desde los shaders de rayos.
        features12.bufferDeviceAddress = VK_TRUE;
        features12.runtimeDescriptorArray = VK_TRUE;
        features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        features12.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
        // El array de texturas de la escena tiene huecos sin escribir.
        features12.descriptorBindingPartiallyBound = VK_TRUE;
    }

    // depthClamp es opcional: si la GPU no lo tiene, la pasada de sombras
    // simplemente prescinde de el.
    depth_clamp_supported_ =
        physical_device_.getFeatures().depthClamp == VK_TRUE;
    depth_bias_clamp_supported_ = physical_device_.getFeatures().depthBiasClamp == VK_TRUE;

    // Texturas comprimidas por bloques (BC1-BC7, las de los DDS): todas las
    // GPU de escritorio las tienen.
    texture_compression_bc_supported_ =
        physical_device_.getFeatures().textureCompressionBC == VK_TRUE;

    auto& features = chain.get<vk::PhysicalDeviceFeatures2>();
    features.features.depthClamp = depth_clamp_supported_ ? VK_TRUE : VK_FALSE;
    features.features.depthBiasClamp = depth_bias_clamp_supported_ ? VK_TRUE : VK_FALSE;
    features.features.textureCompressionBC =
        texture_compression_bc_supported_ ? VK_TRUE : VK_FALSE;
    // ASTC LDR y ETC2 (las de movil): solo si la GPU las tiene (las texturas
    // exportadas a Android en ASTC/ETC2, MobileTextures.h).
    features.features.textureCompressionASTC_LDR = texture_compression_astc_supported_ ? VK_TRUE : VK_FALSE;
    features.features.textureCompressionETC2 = texture_compression_etc2_supported_ ? VK_TRUE : VK_FALSE;
    features.features.multiDrawIndirect = indirect_count_supported_ ? VK_TRUE : VK_FALSE;
    // Lineas (modo Wireframe de la vista Escena del editor).
    fill_mode_non_solid_supported_ = physical_device_.getFeatures().fillModeNonSolid == VK_TRUE;
    features.features.fillModeNonSolid = fill_mode_non_solid_supported_ ? VK_TRUE : VK_FALSE;
    // Teselacion (relieve real de los materiales con mapa de alturas).
    tessellation_supported_ = physical_device_.getFeatures().tessellationShader == VK_TRUE;
    features.features.tessellationShader = tessellation_supported_ ? VK_TRUE : VK_FALSE;
    // Filtro anisotropico (texturas del terreno), si la GPU lo tiene.
    features.features.samplerAnisotropy = physical_device_.getFeatures().samplerAnisotropy;
    features.features.pipelineStatisticsQuery = physical_device_.getFeatures().pipelineStatisticsQuery;
    statistics_supported_ = features.features.pipelineStatisticsQuery == VK_TRUE;
    // Una mezcla distinta en cada imagen de un pase (las siluetas de los arboles).
    independent_blend_supported_ = physical_device_.getFeatures().independentBlend == VK_TRUE;
    features.features.independentBlend = independent_blend_supported_ ? VK_TRUE : VK_FALSE;
    // Dos salidas para mezclar una imagen (el agua: lo que tapa, aparte de la mascara reactiva).
    features.features.dualSrcBlend = physical_device_.getFeatures().dualSrcBlend;
    // Arrays de cubos (las sondas de reflexion con caja, ReflectionProbe):
    // los usaba si la GPU los tiene, pero sin activarlos (error de validacion).
    features.features.imageCubeArray = physical_device_.getFeatures().imageCubeArray;
    // Instancias en los comandos indirectos (batching por material).
    features.features.drawIndirectFirstInstance = VK_TRUE;

    // --- Salida de imagen (DisplayOutput.h): todas opcionales ---
    // present_id + present_wait (ritmo de frames esperando a la
    // presentacion), NVIDIA Reflex (VK_NV_low_latency2), AMD Anti-Lag 2
    // (VK_AMD_anti_lag) y metadatos HDR (VK_EXT_hdr_metadata). Activarlas no
    // cambia nada: solo se usan con low_latency / hdr_output encendidos.
    output_extensions_ = OutputExtensions{};
    vk::PhysicalDevicePresentIdFeaturesKHR present_id_features{};
    vk::PhysicalDevicePresentWaitFeaturesKHR present_wait_features{};
    vk::PhysicalDeviceMemoryPriorityFeaturesEXT memory_priority_features{};
    vk::PhysicalDeviceConditionalRenderingFeaturesEXT conditional_features{};
#if defined(VK_AMD_anti_lag)
    vk::PhysicalDeviceAntiLagFeaturesAMD anti_lag_features{};
#endif
    {
        const char* env = std::getenv("CRAMION_OUTPUT_EXTENSIONS");
        const bool allowed = env == nullptr || std::string_view(env) != "0";
        const auto available = physical_device_.enumerateDeviceExtensionProperties();
        const auto add = [&](const char* name) {
            if (std::none_of(extensions.begin(), extensions.end(), [&](const char* e) { return std::strcmp(e, name) == 0; })) {
                extensions.push_back(name);
            }
        };
        const auto link = [&](auto& features) {
            features.pNext = const_cast<void*>(create_info.pNext);
            create_info.pNext = &features;
        };
        if (allowed && hasExtension(available, VK_KHR_PRESENT_ID_EXTENSION_NAME)) {
            const auto f = physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDevicePresentIdFeaturesKHR>();
            if (f.get<vk::PhysicalDevicePresentIdFeaturesKHR>().presentId) {
                output_extensions_.present_id = true;
                present_id_features.presentId = VK_TRUE;
                add(VK_KHR_PRESENT_ID_EXTENSION_NAME);
                link(present_id_features);
            }
        }
        if (output_extensions_.present_id && hasExtension(available, VK_KHR_PRESENT_WAIT_EXTENSION_NAME)) {
            const auto f = physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDevicePresentWaitFeaturesKHR>();
            if (f.get<vk::PhysicalDevicePresentWaitFeaturesKHR>().presentWait) {
                output_extensions_.present_wait = true;
                present_wait_features.presentWait = VK_TRUE;
                add(VK_KHR_PRESENT_WAIT_EXTENSION_NAME);
                link(present_wait_features);
            }
        }
#if defined(VK_NV_low_latency2)
        // Reflex marca los frames por su present_id y duerme con un semaforo
        // de linea de tiempo (obligatorios en Vulkan 1.2).
        if (output_extensions_.present_id && features12.timelineSemaphore &&
            hasExtension(available, VK_NV_LOW_LATENCY_2_EXTENSION_NAME)) {
            output_extensions_.nv_low_latency2 = true;
            add(VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
        }
#endif
#if defined(VK_AMD_anti_lag)
        if (allowed && hasExtension(available, VK_AMD_ANTI_LAG_EXTENSION_NAME)) {
            const auto f = physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceAntiLagFeaturesAMD>();
            if (f.get<vk::PhysicalDeviceAntiLagFeaturesAMD>().antiLag) {
                output_extensions_.amd_anti_lag = true;
                anti_lag_features.antiLag = VK_TRUE;
                add(VK_AMD_ANTI_LAG_EXTENSION_NAME);
                link(anti_lag_features);
            }
        }
#endif
        if (allowed && hasExtension(available, VK_EXT_HDR_METADATA_EXTENSION_NAME)) {
            output_extensions_.hdr_metadata = true;
            add(VK_EXT_HDR_METADATA_EXTENSION_NAME);
        }
        // Que sale primero de la VRAM cuando no cabe todo (memoryPrioritySupported).
        // CRAMION_MEMORY_PRIORITY=0 lo apaga (pruebas).
        const char* priority_env = std::getenv("CRAMION_MEMORY_PRIORITY");
        memory_priority_supported_ = false;
        if ((priority_env == nullptr || std::string_view(priority_env) != "0") &&
            hasExtension(available, VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME)) {
            const auto f = physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceMemoryPriorityFeaturesEXT>();
            if (f.get<vk::PhysicalDeviceMemoryPriorityFeaturesEXT>().memoryPriority) {
                memory_priority_supported_ = true;
                memory_priority_features.memoryPriority = VK_TRUE;
                add(VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);
                link(memory_priority_features);
            }
        }
        // Lo que decide la propia GPU (conditionalRenderingSupported).
        // CRAMION_CONDITIONAL_RENDERING=0 lo apaga (pruebas).
        const char* conditional_env = std::getenv("CRAMION_CONDITIONAL_RENDERING");
        conditional_rendering_supported_ = false;
        if ((conditional_env == nullptr || std::string_view(conditional_env) != "0") &&
            hasExtension(available, VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME)) {
            const auto f = physical_device_.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceConditionalRenderingFeaturesEXT>();
            if (f.get<vk::PhysicalDeviceConditionalRenderingFeaturesEXT>().conditionalRendering) {
                conditional_rendering_supported_ = true;
                conditional_features.conditionalRendering = VK_TRUE;
                add(VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME);
                link(conditional_features);
            }
        }
        create_info.setPEnabledExtensionNames(extensions);
        enabled_extensions_.assign(extensions.begin(), extensions.end());
        std::cout << "[Vulkan] Salida: present_id " << (output_extensions_.present_id ? "si" : "no") << ", present_wait "
                  << (output_extensions_.present_wait ? "si" : "no") << ", Reflex "
                  << (output_extensions_.nv_low_latency2 ? "si" : "no") << ", Anti-Lag 2 "
                  << (output_extensions_.amd_anti_lag ? "si" : "no") << ", metadatos HDR "
                  << (output_extensions_.hdr_metadata ? "si" : "no") << "\n";
    }

    device_ = vk::raii::Device(physical_device_, create_info);

    graphics_queue_ = vk::raii::Queue(device_, queue_families_.graphics, 0);
    present_queue_ = vk::raii::Queue(device_, queue_families_.present, 0);
    if (transfer_family_ != UINT32_MAX) {
        transfer_queue_ = vk::raii::Queue(device_, transfer_family_, 0);
        std::cout << "[Vulkan] Cola de transferencia dedicada (familia " << transfer_family_
                  << "): las subidas copian alli\n";
    }

    // Pool aparte para los comandos de usar y tirar (copias de staging).
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eTransient;
    pool_info.queueFamilyIndex = queue_families_.graphics;
    transient_pool_ = vk::raii::CommandPool(device_, pool_info);

    std::cout << "[Vulkan] Trazado de rayos por hardware: "
              << (ray_tracing_supported_ ? "disponible" : "no disponible") << "\n";
    std::cout << "[Vulkan] Dispositivo logico creado (familia graficos = "
              << queue_families_.graphics << ", presentacion = " << queue_families_.present
              << ")\n";

    compat::Caps caps;
    caps.api_version = api_version_;
    caps.dynamic_rendering = true;
    caps.synchronization2 = true;
    caps.tessellation = tessellation_supported_;
    caps.separate_depth_stencil_layouts = true;
    caps.lite = false;
    compat::setDevice(device_, caps);
}

// Modo compatible: lo que la GPU tenga. Dynamic rendering y synchronization2
// nativos si los tiene (Vulkan 1.3 o sus extensiones KHR); si no, los emula
// VulkanCompat. Sin trazado de rayos, mesh shaders, teselacion ni comandos
// indirectos generados en la GPU.
void VulkanDevice::createCompatLogicalDevice(const char* reason) {
    compat_mode_ = true;
    transfer_family_ = UINT32_MAX;  // todo en la cola de graficos
    compat_reason_ = reason != nullptr ? reason : "";
    const std::uint32_t api = api_version_;
    const auto available = physical_device_.enumerateDeviceExtensionProperties();
    const auto has = [&](const char* name) { return hasExtension(available, name); };

    const std::set<std::uint32_t> unique_families = {queue_families_.graphics, queue_families_.present};
    const float priority = 1.0f;
    std::vector<vk::DeviceQueueCreateInfo> queue_infos;
    for (const std::uint32_t family : unique_families) {
        vk::DeviceQueueCreateInfo info{};
        info.queueFamilyIndex = family;
        info.queueCount = 1;
        info.pQueuePriorities = &priority;
        queue_infos.push_back(info);
    }

    std::vector<const char*> extensions(kRequiredDeviceExtensions.begin(), kRequiredDeviceExtensions.end());
    const bool core13 = api >= VK_API_VERSION_1_3;
    const bool core11 = api >= VK_API_VERSION_1_1;
    // VK_KHR_dynamic_rendering pide VK_KHR_depth_stencil_resolve (y este
    // VK_KHR_create_renderpass2), del nucleo desde 1.2.
    const bool dynamic_extension = !core13 && core11 && has(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) &&
                                   (api >= VK_API_VERSION_1_2 || (has(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME) &&
                                                                  has(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME)));
    const bool sync2_extension = !core13 && core11 && has(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);

    // Que tiene de verdad (vkGetPhysicalDeviceFeatures2 desde Vulkan 1.1; las
    // basicas en la misma consulta).
    vk::PhysicalDeviceDynamicRenderingFeatures dynamic_query{};
    vk::PhysicalDeviceSynchronization2Features sync_query{};
    vk::PhysicalDeviceFeatures base = physical_device_.getFeatures();
    if (core11) {
        vk::PhysicalDeviceFeatures2 query{};
        void* next = nullptr;
        if (core13 || dynamic_extension) {
            dynamic_query.pNext = next;
            next = &dynamic_query;
        }
        if (core13 || sync2_extension) {
            sync_query.pNext = next;
            next = &sync_query;
        }
        query.pNext = next;
        physical_device_.getDispatcher()->vkGetPhysicalDeviceFeatures2(
            static_cast<VkPhysicalDevice>(*physical_device_), reinterpret_cast<VkPhysicalDeviceFeatures2*>(&query));
        base = query.features;
    }
    // CRAMION_VK_EMULATE=1: como un movil sin ellos (pruebas en PC de los
    // render passes y las barreras de Vulkan 1.0 de VulkanCompat).
    const char* emulate = std::getenv("CRAMION_VK_EMULATE");
    const bool forced_emulation = emulate != nullptr && emulate[0] != '\0' && emulate[0] != '0';
    const bool dynamic_rendering = dynamic_query.dynamicRendering == VK_TRUE && !forced_emulation;
    const bool synchronization2 = sync_query.synchronization2 == VK_TRUE && !forced_emulation;

    // --- Lo que se activa ---
    vk::PhysicalDeviceFeatures2 enabled2{};
    vk::PhysicalDeviceFeatures& enabled = enabled2.features;
    enabled.samplerAnisotropy = base.samplerAnisotropy;
    enabled.depthClamp = base.depthClamp;
    enabled.depthBiasClamp = base.depthBiasClamp;
    enabled.fillModeNonSolid = base.fillModeNonSolid;
    enabled.independentBlend = base.independentBlend;
    enabled.dualSrcBlend = base.dualSrcBlend;
    independent_blend_supported_ = base.independentBlend == VK_TRUE;
    enabled.fragmentStoresAndAtomics = base.fragmentStoresAndAtomics;
    enabled.imageCubeArray = base.imageCubeArray;
    enabled.fullDrawIndexUint32 = base.fullDrawIndexUint32;
    // Los decals y los VFX indexan sus arrays de texturas con un valor de cada
    // instancia.
    enabled.shaderSampledImageArrayDynamicIndexing = base.shaderSampledImageArrayDynamicIndexing;
    enabled.shaderStorageBufferArrayDynamicIndexing = base.shaderStorageBufferArrayDynamicIndexing;
    enabled.drawIndirectFirstInstance = base.drawIndirectFirstInstance;
    draw_indirect_first_instance_ = base.drawIndirectFirstInstance == VK_TRUE;
    // ETC2 y ASTC (las de movil): las texturas exportadas a Android
    // (MobileTextures.h) se suben tal cual si la GPU las tiene.
    enabled.textureCompressionBC = base.textureCompressionBC;
    enabled.textureCompressionASTC_LDR = base.textureCompressionASTC_LDR;
    enabled.textureCompressionETC2 = base.textureCompressionETC2;
    depth_clamp_supported_ = base.depthClamp == VK_TRUE;
    depth_bias_clamp_supported_ = base.depthBiasClamp == VK_TRUE;
    texture_compression_bc_supported_ = base.textureCompressionBC == VK_TRUE;
    fill_mode_non_solid_supported_ = base.fillModeNonSolid == VK_TRUE;
    tessellation_supported_ = false;
    indirect_count_supported_ = false;
    ray_tracing_supported_ = false;
    opacity_micromap_supported_ = false;
    ray_tracing_pipeline_supported_ = false;
    invocation_reorder_supported_ = false;
    mesh_shader_supported_ = false;

    vk::PhysicalDeviceDynamicRenderingFeatures dynamic_enable{};
    dynamic_enable.dynamicRendering = VK_TRUE;
    vk::PhysicalDeviceSynchronization2Features sync_enable{};
    sync_enable.synchronization2 = VK_TRUE;
    void* next = nullptr;
    if (dynamic_rendering) {
        dynamic_enable.pNext = next;
        next = &dynamic_enable;
        if (dynamic_extension) {
            extensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
            if (api < VK_API_VERSION_1_2) {
                extensions.push_back(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME);
                extensions.push_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
            }
        }
    }
    if (synchronization2) {
        sync_enable.pNext = next;
        next = &sync_enable;
        if (sync2_extension) extensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
    }
    if (has(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) && core11) {
        memory_budget_supported_ = true;
        extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    }
    // Si el dispositivo es un subconjunto portable (MoltenVK, capas de
    // emulacion de perfiles), la especificacion obliga a activarlo.
    if (has("VK_KHR_portability_subset")) extensions.push_back("VK_KHR_portability_subset");

    vk::DeviceCreateInfo create_info{};
    create_info.setQueueCreateInfos(queue_infos);
    create_info.setPEnabledExtensionNames(extensions);
    if (core11) {
        enabled2.pNext = next;
        create_info.pNext = &enabled2;
    } else {
        create_info.pEnabledFeatures = &enabled;
    }
    enabled_extensions_.assign(extensions.begin(), extensions.end());
    device_ = vk::raii::Device(physical_device_, create_info);

    graphics_queue_ = vk::raii::Queue(device_, queue_families_.graphics, 0);
    present_queue_ = vk::raii::Queue(device_, queue_families_.present, 0);
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eTransient;
    pool_info.queueFamilyIndex = queue_families_.graphics;
    transient_pool_ = vk::raii::CommandPool(device_, pool_info);

    compat::Caps caps;
    caps.api_version = api;
    caps.dynamic_rendering = dynamic_rendering;
    caps.synchronization2 = synchronization2;
    caps.tessellation = false;
    // Los combinados de profundidad y stencil: validos desde Vulkan 1.0.
    caps.separate_depth_stencil_layouts = false;
    caps.lite = true;
    caps.reason = compat_reason_.c_str();
    compat::setDevice(device_, caps);

    std::cout << "[Vulkan] Modo compatible (" << compat_reason_ << "): Vulkan " << VK_API_VERSION_MAJOR(api) << '.'
              << VK_API_VERSION_MINOR(api) << ", dynamic rendering " << (dynamic_rendering ? "nativo" : "emulado")
              << ", synchronization2 " << (synchronization2 ? "nativo" : "emulado") << ", texturas por shader "
              << limits_.maxPerStageDescriptorSamplers << "/" << limits_.maxPerStageDescriptorSampledImages
              << ", storage buffers " << limits_.maxPerStageDescriptorStorageBuffers << ", destinos de color "
              << limits_.maxColorAttachments << "\n";
}

std::uint32_t VulkanDevice::findTransferFamily(const vk::raii::PhysicalDevice& candidate, std::uint32_t graphics,
                                              std::uint32_t present) {
    const char* disabled = std::getenv("CRAMION_VK_NO_TRANSFER_QUEUE");
    if (disabled != nullptr && disabled[0] != '\0' && disabled[0] != '0') return UINT32_MAX;
    const auto families = candidate.getQueueFamilyProperties();
    // La de solo copias (el motor DMA de las GPU de escritorio); si no, una de
    // computo sin graficos. Con granularidad de 1x1x1: las copias de los mips
    // pequenos (4x4, 1x1) no tienen que ser multiplos de nada.
    std::uint32_t best = UINT32_MAX;
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(families.size()); ++i) {
        const vk::QueueFamilyProperties& family = families[i];
        if (i == graphics || i == present || family.queueCount == 0) continue;
        if (!(family.queueFlags & vk::QueueFlagBits::eTransfer) || (family.queueFlags & vk::QueueFlagBits::eGraphics)) {
            continue;
        }
        const vk::Extent3D granularity = family.minImageTransferGranularity;
        if (granularity.width != 1 || granularity.height != 1 || granularity.depth != 1) continue;
        const bool pure = !(family.queueFlags & vk::QueueFlagBits::eCompute);
        if (pure) return i;
        if (best == UINT32_MAX) best = i;
    }
    return best;
}

void VulkanDevice::createAllocator(const VulkanInstance& instance) {
    // VMA con las funciones del dispositivo (las de vulkan-hpp ya cargadas).
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = &::vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = device_.getDispatcher()->vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo info{};
    info.physicalDevice = static_cast<VkPhysicalDevice>(*physical_device_);
    info.device = static_cast<VkDevice>(*device_);
    info.instance = static_cast<VkInstance>(*instance.handle());
    info.pVulkanFunctions = &functions;
    // La version que se usa de verdad (la menor entre GPU e instancia); VMA
    // con 1.0 se apana sin las funciones *2.
    info.vulkanApiVersion = std::min<std::uint32_t>(api_version_, VK_API_VERSION_1_3);
    // Bloques de 32 MB (VMA los hace de 256): un bloque solo se devuelve cuando esta
    // vacio, y con el streaming quedaban a medias cientos de MB que nadie usaba. Lo
    // que pesa 1 MB o mas va suelto (ownMemory).
    info.preferredLargeHeapBlockSize = 32ull << 20;
    if (memory_budget_supported_ && api_version_ >= VK_API_VERSION_1_1) {
        info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    }
    if (ray_tracing_supported_) info.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    if (memory_priority_supported_) info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_PRIORITY_BIT;
    VmaAllocator allocator = nullptr;
    if (vmaCreateAllocator(&info, &allocator) != VK_SUCCESS) {
        throw std::runtime_error("No se pudo crear el asignador de memoria (VMA).");
    }
    allocator_ = allocator;
    if (ray_tracing_supported_) createRayPools();

    // Anillo de staging: 64 MB en escritorio, 16 MB en el modo compatible
    // (moviles: la memoria es la misma que la del sistema).
    const vk::DeviceSize ring_size = compat_mode_ ? (16ull << 20) : (64ull << 20);
    try {
        staging_ring_ = std::make_shared<StagingRing>(*this, ring_size);
    } catch (const std::exception& e) {
        // Sin anillo: cada lote usa su propio staging (como antes).
        std::cerr << "[Vulkan] Sin anillo de staging: " << e.what() << "\n";
        staging_ring_.reset();
    }
}

bool VulkanDevice::ownMemory(vk::DeviceSize size) const {
    if (size < kOwnMemoryBytes || allocator_ == nullptr) return false;
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator_, budgets.data());
    std::uint64_t blocks = 0;
    for (const VmaBudget& budget : budgets) blocks += budget.statistics.blockCount;
    static const std::uint64_t limit = physical_device_.getProperties().limits.maxMemoryAllocationCount;
    return blocks < limit / 2;
}

void VulkanDevice::createRayPools() {
    VkBufferCreateInfo buffer{};
    buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer.size = 65536;
    buffer.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                   VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                   VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    VmaAllocationCreateInfo wanted{};
    wanted.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    std::uint32_t type = 0;
    if (vmaFindMemoryTypeIndexForBufferInfo(allocator_, &buffer, &wanted, &type) != VK_SUCCESS) return;
    ray_memory_type_ = type;
    for (VmaPool_T*& ray_pool : ray_pools_) {
        VmaPoolCreateInfo info{};
        info.memoryTypeIndex = type;
        info.priority = kRayMemoryPriority;
        VmaPool pool = nullptr;
        if (vmaCreatePool(allocator_, &info, &pool) == VK_SUCCESS) ray_pool = pool;
    }
}

void VulkanDevice::destroyAllocator() {
    staging_ring_.reset();
    if (allocator_ == nullptr) return;
    // Con recursos aun vivos, destruir el asignador dejaria sus memorias
    // colgando (y VMA lo trata como un fallo): se avisa y se deja (el proceso
    // termina igual).
    VmaTotalStatistics stats{};
    vmaCalculateStatistics(allocator_, &stats);
    if (stats.total.statistics.allocationCount > 0) {
        std::cerr << "[Vulkan] Quedan " << stats.total.statistics.allocationCount
                  << " recursos sin liberar al cerrar el dispositivo (no se destruye el asignador)\n";
        allocator_ = nullptr;
        ray_pools_[0] = ray_pools_[1] = nullptr;
        return;
    }
    for (VmaPool_T*& pool : ray_pools_) {
        if (pool != nullptr) vmaDestroyPool(allocator_, pool);
        pool = nullptr;
    }
    vmaDestroyAllocator(allocator_);
    allocator_ = nullptr;
}

bool VulkanDevice::debugLog() {
    static const bool enabled = []() {
        const char* level = std::getenv("CRAMION_LOG_LEVEL");
        if (level != nullptr) {
            const std::string_view value(level);
            if (value == "debug" || value == "DEBUG" || value == "trace" || value == "TRACE") return true;
        }
        const char* verbose = std::getenv("CRAMION_VK_VERBOSE");
        return verbose != nullptr && verbose[0] != '\0' && verbose[0] != '0';
    }();
    return enabled;
}

void VulkanDevice::setObjectName(vk::ObjectType type, std::uint64_t handle, const char* name) const {
    if (!debug_labels_enabled_ || handle == 0 || name == nullptr || name[0] == '\0') return;
    if (*device_ == VK_NULL_HANDLE) return;
    // La funcion la carga vulkan-hpp con el dispositivo; nula si la instancia
    // no trae VK_EXT_debug_utils (no deberia pasar con debug_labels_enabled_).
    const auto set_name = device_.getDispatcher()->vkSetDebugUtilsObjectNameEXT;
    if (set_name == nullptr) return;
    VkDebugUtilsObjectNameInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    info.objectType = static_cast<VkObjectType>(type);
    info.objectHandle = handle;
    info.pObjectName = name;
    // Un nombre que falla no es motivo para parar: se ignora el resultado.
    (void)set_name(static_cast<VkDevice>(*device_), &info);
}

void VulkanDevice::selectDepthFormat() {
    // De mas a menos preciso; D32 es el habitual en GPU de escritorio.
    // Primero los que no tienen stencil (el motor no lo usa): sin layouts
    // separados de profundidad (modo compatible) las barreras de uno con
    // stencil tendrian que incluir tambien ese aspecto. D16 es obligatorio en
    // cualquier GPU con Vulkan, asi que siempre hay alguno sin stencil.
    constexpr std::array<vk::Format, 5> kCandidates = {
        vk::Format::eD32Sfloat,
        vk::Format::eX8D24UnormPack32,
        vk::Format::eD16Unorm,
        vk::Format::eD32SfloatS8Uint,
        vk::Format::eD24UnormS8Uint,
    };

    for (const vk::Format candidate : kCandidates) {
        const auto properties = physical_device_.getFormatProperties(candidate);

        // Ademas de servir de attachment, la pasada de iluminacion lo muestrea
        // para reconstruir la posicion del mundo.
        const vk::FormatFeatureFlags required =
            vk::FormatFeatureFlagBits::eDepthStencilAttachment |
            vk::FormatFeatureFlagBits::eSampledImage;

        if ((properties.optimalTilingFeatures & required) == required) {
            depth_format_ = candidate;
            std::cout << "[Vulkan] Formato de profundidad: " << vk::to_string(depth_format_)
                      << "\n";
            return;
        }
    }

    throw std::runtime_error("La GPU no admite ningun formato de profundidad conocido.");
}

std::uint32_t VulkanDevice::findMemoryType(std::uint32_t type_bits,
                                           vk::MemoryPropertyFlags properties) const {
    const auto memory_properties = physical_device_.getMemoryProperties();

    for (std::uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i) {
        const bool type_allowed = (type_bits & (1u << i)) != 0;
        const bool has_properties =
            (memory_properties.memoryTypes[i].propertyFlags & properties) == properties;

        if (type_allowed && has_properties) {
            return i;
        }
    }

    throw std::runtime_error("No hay ningun tipo de memoria compatible con lo solicitado.");
}

void VulkanDevice::submitOneTime(
    const std::function<void(const vk::raii::CommandBuffer&)>& record) const {
    vk::CommandBufferAllocateInfo allocate_info{};
    allocate_info.commandPool = *transient_pool_;
    allocate_info.level = vk::CommandBufferLevel::ePrimary;
    allocate_info.commandBufferCount = 1;

    // El pool y la cola se comparten entre hilos: el pool mientras se graba
    // (y al liberar), la cola solo al enviar. La espera, sin nada puesto.
    std::unique_lock pool_lock(transient_mutex_);
    std::optional<vk::raii::CommandBuffers> buffers;
    buffers.emplace(device_, allocate_info);
    const vk::raii::CommandBuffer& cmd = buffers->front();

    vk::CommandBufferBeginInfo begin_info{};
    begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    cmd.begin(begin_info);

    record(cmd);

    cmd.end();
    pool_lock.unlock();

    const vk::CommandBuffer raw = *cmd;
    vk::SubmitInfo submit_info{};
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &raw;

    // Una fence propia evita bloquear toda la cola con un waitIdle.
    vk::raii::Fence fence(device_, vk::FenceCreateInfo{});
    {
        const std::lock_guard queue_lock(queue_mutex_);
        graphics_queue_.submit(submit_info, *fence);
    }

    // Con tope (waitFence): un cuelgue ya no deja el hilo esperando siempre.
    // El command buffer se suelta tambien si la espera lanza.
    try {
        waitFence(*fence, "comando de un solo uso");
    } catch (...) {
        pool_lock.lock();
        buffers.reset();
        throw;
    }
    pool_lock.lock();
    buffers.reset();
    pool_lock.unlock();
}

// -----------------------------------------------------------------------------
// Dispositivo perdido: informe (marcas + VK_EXT_device_fault) y esperas con tope
// -----------------------------------------------------------------------------

namespace {

struct DeviceLostState {
    std::mutex mutex;
    VulkanDevice::DeviceLostReport report;
    VulkanDevice::DeviceLostHandler handler;
    std::atomic<bool> lost{false};
    bool notified = false;
};

DeviceLostState& deviceLostState() {
    static DeviceLostState state;
    return state;
}

// %LOCALAPPDATA%/Cramion/Crashes (la misma carpeta que los informes de
// cierre del editor; si no hay LOCALAPPDATA, la temporal). Vacia si no se
// puede crear.
std::filesystem::path crashFolder() {
    std::filesystem::path base;
    if (const char* local = std::getenv("LOCALAPPDATA"); local != nullptr && *local != '\0') {
        base = local;
    } else {
        std::error_code error;
        base = std::filesystem::temp_directory_path(error);
        if (error) return {};
    }
    const std::filesystem::path folder = base / "Cramion" / "Crashes";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    return error ? std::filesystem::path{} : folder;
}

std::string hex64(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "0x%016llx", static_cast<unsigned long long>(value));
    return text;
}

const char* faultAddressType(VkDeviceFaultAddressTypeEXT type) {
    switch (type) {
        case VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT: return "ninguna";
        case VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT: return "lectura no valida";
        case VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT: return "escritura no valida";
        case VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT: return "ejecucion no valida";
        case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT: return "instruccion (desconocida)";
        case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT: return "instruccion no valida";
        case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT: return "instruccion que fallo";
        default: return "?";
    }
}

}  // namespace

std::string VulkanDevice::deviceFaultText() const {
    if (!device_fault_enabled_ || *device_ == VK_NULL_HANDLE) return {};
    const auto get = device_.getDispatcher()->vkGetDeviceFaultInfoEXT;
    if (get == nullptr) return {};
    const VkDevice device = static_cast<VkDevice>(*device_);
    // Dos pasadas: cuantos datos hay y despues los datos.
    VkDeviceFaultCountsEXT counts{};
    counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
    VkResult result = get(device, &counts, nullptr);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
        return "VK_EXT_device_fault: sin datos (" + vk::to_string(static_cast<vk::Result>(result)) + ")\n";
    }
    std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
    std::vector<VkDeviceFaultVendorInfoEXT> vendors(counts.vendorInfoCount);
    counts.vendorBinarySize = 0;  // deviceFaultVendorBinary no se activa
    VkDeviceFaultInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
    info.pAddressInfos = addresses.empty() ? nullptr : addresses.data();
    info.pVendorInfos = vendors.empty() ? nullptr : vendors.data();
    result = get(device, &counts, &info);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
        return "VK_EXT_device_fault: sin datos (" + vk::to_string(static_cast<vk::Result>(result)) + ")\n";
    }
    std::string text = "VK_EXT_device_fault: ";
    text += info.description[0] != '\0' ? info.description : "(sin descripcion)";
    text += "\n";
    for (std::uint32_t i = 0; i < counts.addressInfoCount && i < addresses.size(); ++i) {
        const VkDeviceFaultAddressInfoEXT& a = addresses[i];
        // La direccion es aproximada: el rango [dir & ~(precision-1), +precision).
        const std::uint64_t precision = std::max<std::uint64_t>(a.addressPrecision, 1);
        const std::uint64_t low = a.reportedAddress & ~(precision - 1);
        text += "  direccion " + std::to_string(i) + ": " + faultAddressType(a.addressType) + " en " +
                hex64(a.reportedAddress) + " (rango " + hex64(low) + " - " + hex64(low + precision) + ")\n";
    }
    for (std::uint32_t i = 0; i < counts.vendorInfoCount && i < vendors.size(); ++i) {
        const VkDeviceFaultVendorInfoEXT& v = vendors[i];
        text += "  fabricante " + std::to_string(i) + ": " + std::string(v.description) + " (codigo " +
                hex64(v.vendorFaultCode) + ", dato " + hex64(v.vendorFaultData) + ")\n";
    }
    if (counts.addressInfoCount == 0 && counts.vendorInfoCount == 0 && info.description[0] == '\0') {
        text += "  (el driver no dio detalles)\n";
    }
    return text;
}

void VulkanDevice::reportDeviceLost(const char* where, const std::string& detail) const {
    DeviceLostState& state = deviceLostState();
    if (state.lost.exchange(true)) return;  // una vez (despues falla todo a la vez)
    std::string text = "Cramion: se perdio el dispositivo de la GPU (ErrorDeviceLost)\n";
    text += "Donde: " + std::string(where != nullptr ? where : "?") + "\n";
    if (!detail.empty()) text += "Detalle: " + detail + "\n";
    text += "GPU: " + device_name_ + " (Vulkan " + std::to_string(VK_API_VERSION_MAJOR(api_version_)) + "." +
            std::to_string(VK_API_VERSION_MINOR(api_version_)) + "." + std::to_string(VK_API_VERSION_PATCH(api_version_)) +
            ")\n";
    try {
        const vk::PhysicalDeviceProperties properties = physical_device_.getProperties();
        text += "Driver: " + hex64(properties.driverVersion) + "\n";
    } catch (const std::exception&) {
    }
    // Ultimas marcas (CRAMION_GPU_CHECKPOINTS=1, NVIDIA): en que pase iba.
    if (checkpoints_enabled_ && *graphics_queue_ != VK_NULL_HANDLE) {
        try {
            const std::vector<vk::CheckpointDataNV> marks = graphics_queue_.getCheckpointDataNV();
            text += "Ultimas marcas de la GPU:";
            for (const vk::CheckpointDataNV& mark : marks) {
                const char* name = mark.pCheckpointMarker != nullptr ? static_cast<const char*>(mark.pCheckpointMarker) : "?";
                text += " [" + vk::to_string(mark.stage) + ": " + name + "]";
            }
            text += "\n";
        } catch (const std::exception& e) {
            text += std::string("No se pudieron leer las marcas de la GPU: ") + e.what() + "\n";
        }
    } else {
        text += "Marcas de la GPU: apagadas (CRAMION_GPU_CHECKPOINTS=1 para saber en que pase iba)\n";
    }
    if (device_fault_enabled_) {
        try {
            text += deviceFaultText();
        } catch (const std::exception& e) {
            text += std::string("VK_EXT_device_fault: ") + e.what() + "\n";
        }
    } else {
        text += "VK_EXT_device_fault: no disponible en esta GPU\n";
    }
    // Memoria de video en ese momento (sin VRAM libre el driver tambien acaba asi).
    std::uint64_t used = 0, budget = 0;
    try {
        if (videoMemory(used, budget)) {
            text += "VRAM: " + std::to_string(used >> 20) + " de " + std::to_string(budget >> 20) + " MB\n";
        }
    } catch (const std::exception&) {
    }

    std::filesystem::path file;
    if (const std::filesystem::path folder = crashFolder(); !folder.empty()) {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char name[64];
        std::strftime(name, sizeof(name), "DeviceLost-%Y%m%d-%H%M%S.txt", &local);
        file = folder / name;
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
        if (!out) file.clear();
    }
    std::cerr << "[Vulkan] " << text;
    if (!file.empty()) std::cerr << "[Vulkan] Informe de la perdida del dispositivo: " << file.string() << "\n";
    const std::lock_guard lock(state.mutex);
    state.report.where = where != nullptr ? where : "?";
    state.report.text = std::move(text);
    state.report.file = std::move(file);
}

void VulkanDevice::setDeviceLostHandler(DeviceLostHandler handler) {
    DeviceLostState& state = deviceLostState();
    const std::lock_guard lock(state.mutex);
    state.handler = std::move(handler);
}

void VulkanDevice::notifyDeviceLost() {
    DeviceLostState& state = deviceLostState();
    if (!state.lost.load()) return;
    DeviceLostHandler handler;
    DeviceLostReport report;
    {
        const std::lock_guard lock(state.mutex);
        if (state.notified || !state.handler) return;
        state.notified = true;
        handler = state.handler;
        report = state.report;
    }
    // Fuera del cerrojo: el editor guarda la escena (puede tardar y loguear).
    try {
        handler(report);
    } catch (const std::exception& e) {
        std::cerr << "[Vulkan] El aviso de dispositivo perdido fallo: " << e.what() << "\n";
    } catch (...) {
        std::cerr << "[Vulkan] El aviso de dispositivo perdido fallo.\n";
    }
}

bool VulkanDevice::deviceLostOccurred() { return deviceLostState().lost.load(); }

VulkanDevice::DeviceLostReport VulkanDevice::deviceLostReport() {
    DeviceLostState& state = deviceLostState();
    const std::lock_guard lock(state.mutex);
    return state.report;
}

std::uint64_t VulkanDevice::gpuTimeoutNanoseconds() {
    static const std::uint64_t timeout = []() -> std::uint64_t {
        // 10 s: muy por encima del TDR de Windows (2 s por envio) y de
        // cualquier espera legitima (una cola con varios envios grandes).
        std::uint64_t ms = 10000;
        if (const char* value = std::getenv("CRAMION_GPU_TIMEOUT_MS"); value != nullptr && *value != '\0') {
            ms = std::strtoull(value, nullptr, 10);
        }
        return ms == 0 ? UINT64_MAX : ms * 1'000'000ull;
    }();
    return timeout;
}

void VulkanDevice::waitFence(vk::Fence fence, const char* where) const {
    // GPU-CUELGUE: perdida ya (o dada por perdida tras el tope): no se vuelve a esperar. Con el tope
    // la GPU sigue atascada de verdad y cada espera era otro tope (o infinita) en los destructores.
    // (Vuelve sin lanzar: estas esperas tambien van en destructores durante el desenrollado.)
    if (deviceLostOccurred()) return;
    const std::uint64_t limit = gpuTimeoutNanoseconds();
    constexpr std::uint64_t kWarn = 2'000'000'000ull;  // 2 s: aviso en el log
    const auto start = std::chrono::steady_clock::now();
    const VkDevice device = static_cast<VkDevice>(*device_);
    const VkFence raw = static_cast<VkFence>(fence);
    const auto wait = device_.getDispatcher()->vkWaitForFences;
    // La primera espera, hasta el aviso (o el tope si es menor).
    VkResult result = wait(device, 1, &raw, VK_TRUE, std::min(limit, kWarn));
    if (result == VK_TIMEOUT && limit > kWarn) {
        std::cerr << "[Vulkan] La GPU lleva 2 s sin terminar (" << where << ")...\n";
        const std::uint64_t rest = limit == UINT64_MAX ? UINT64_MAX : limit - kWarn;
        result = wait(device, 1, &raw, VK_TRUE, rest);
    }
    if (result == VK_SUCCESS) return;
    const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    std::string detail;
    if (result == VK_TIMEOUT) {
        detail = "la GPU no termino en " + std::to_string(static_cast<int>(seconds + 0.5f)) +
                 " s (tope CRAMION_GPU_TIMEOUT_MS): se trata como dispositivo perdido";
    } else {
        detail = "vkWaitForFences: " + vk::to_string(static_cast<vk::Result>(result));
    }
    reportDeviceLost(where, detail);
    throw vk::DeviceLostError(std::string(where) + ": " + detail);
}

bool VulkanDevice::notifyTransferQueueOutOfBand() const {
#if defined(VK_NV_low_latency2)
    if (!output_extensions_.nv_low_latency2 || !hasTransferQueue() || *transfer_queue_ == VK_NULL_HANDLE) return false;
    vk::OutOfBandQueueTypeInfoNV info{};
    info.queueType = vk::OutOfBandQueueTypeNV::eRender;
    const std::lock_guard queue_lock(transfer_queue_mutex_);
    transfer_queue_.notifyOutOfBandNV(info);
    return true;
#else
    return false;
#endif
}

void VulkanDevice::waitIdle() const {
    // GPU-CUELGUE: tras darla por perdida por el tope (CRAMION_GPU_TIMEOUT_MS) el driver NO la ve
    // perdida: vkDeviceWaitIdle esperaba para siempre al trabajo atascado y el juego quedaba
    // congelado al cerrar, sin el mensaje de error. Perdida = no hay nada que esperar.
    if (deviceLostOccurred()) return;
    if (*device_ != VK_NULL_HANDLE) {
        // vkDeviceWaitIdle exige acceso exclusivo a TODAS las colas del
        // dispositivo: antes solo se tomaba la de graficos y un hilo de
        // streaming podia enviar a la vez a la cola de transferencia (uso no
        // valido; candidato al ErrorDeviceLost con streaming). Ningun envio
        // anida los dos mutex, asi que tomarlos juntos no puede bloquearse.
        const std::scoped_lock lock(queue_mutex_, transfer_queue_mutex_);
        try {
            device_.waitIdle();
        } catch (const vk::DeviceLostError& e) {
            // Dispositivo perdido: si ya se esta saliendo por otra excepcion
            // (limpieza, destructores), lanzar otra aqui era std::terminate
            // sin informe (los cierres del editor con Overthrow). Se avisa y
            // se deja seguir a la primera.
            std::cerr << "[Vulkan] Dispositivo perdido (ErrorDeviceLost) en waitIdle: " << e.what() << "\n";
            reportDeviceLost("waitIdle", e.what());
            if (std::uncaught_exceptions() > 0) return;
            throw;
        }
    }
}

std::shared_ptr<GpuTicket> VulkanDevice::submitUpload(vk::CommandBuffer transfer, vk::CommandBuffer graphics,
                                                      std::shared_ptr<const void> keep_alive) const {
    if (!transfer && !graphics) return nullptr;  // nada que enviar
    if (transfer && *transfer_queue_ == VK_NULL_HANDLE) {
        throw std::runtime_error("submitUpload: copias para una cola de transferencia que no existe.");
    }
    auto ticket = std::make_shared<GpuTicket>();
    ticket->device_ = &device_;
    ticket->owner_ = this;
    ticket->fence_ = vk::raii::Fence(device_, vk::FenceCreateInfo{});

    AsyncSubmit entry;
    entry.ticket = ticket;
    entry.upload = true;
    if (keep_alive) entry.keep_alive.push_back(std::move(keep_alive));

    if (transfer && graphics) {
        // Copias en la cola de transferencia -> semaforo -> la de graficos
        // recibe la propiedad. La fence va en el ultimo envio.
        auto semaphore = std::make_shared<vk::raii::Semaphore>(device_, vk::SemaphoreCreateInfo{});
        const vk::Semaphore raw_semaphore = **semaphore;
        vk::SubmitInfo copy_submit{};
        copy_submit.commandBufferCount = 1;
        copy_submit.pCommandBuffers = &transfer;
        copy_submit.signalSemaphoreCount = 1;
        copy_submit.pSignalSemaphores = &raw_semaphore;
        {
            const std::lock_guard queue_lock(transfer_queue_mutex_);
            transfer_queue_.submit(copy_submit, nullptr);
        }
        const vk::PipelineStageFlags wait_stage = vk::PipelineStageFlagBits::eAllCommands;
        vk::SubmitInfo graphics_submit{};
        graphics_submit.waitSemaphoreCount = 1;
        graphics_submit.pWaitSemaphores = &raw_semaphore;
        graphics_submit.pWaitDstStageMask = &wait_stage;
        graphics_submit.commandBufferCount = 1;
        graphics_submit.pCommandBuffers = &graphics;
        {
            const std::lock_guard queue_lock(queue_mutex_);
            graphics_queue_.submit(graphics_submit, *ticket->fence_);
        }
        // El semaforo vive hasta que termina la espera de la cola de graficos.
        entry.keep_alive.push_back(std::move(semaphore));
    } else if (transfer) {
        vk::SubmitInfo copy_submit{};
        copy_submit.commandBufferCount = 1;
        copy_submit.pCommandBuffers = &transfer;
        const std::lock_guard queue_lock(transfer_queue_mutex_);
        transfer_queue_.submit(copy_submit, *ticket->fence_);
    } else {
        vk::SubmitInfo graphics_submit{};
        graphics_submit.commandBufferCount = 1;
        graphics_submit.pCommandBuffers = &graphics;
        const std::lock_guard queue_lock(queue_mutex_);
        graphics_queue_.submit(graphics_submit, *ticket->fence_);
    }

    const std::lock_guard lock(async_mutex_);
    async_.push_back(std::move(entry));
    return ticket;
}

// -----------------------------------------------------------------------------
// Envios sin espera (streaming de terrenos, texturas de capas, vegetacion)
// -----------------------------------------------------------------------------

bool GpuTicket::done() const {
    if (signaled_.load(std::memory_order_acquire)) return true;
    if (!*fence_) return true;
    try {
        if (fence_.getStatus() != vk::Result::eSuccess) return false;
    } catch (const std::exception&) {
        // Dispositivo perdido: no queda nada que esperar.
    }
    signaled_.store(true, std::memory_order_release);
    return true;
}

void GpuTicket::wait() const {
    if (done() || device_ == nullptr) return;
    if (owner_ != nullptr) {
        // Con tope: un cuelgue lanza vk::DeviceLostError con su informe.
        owner_->waitFence(*fence_, "espera de un envio (GpuTicket)");
    } else {
        (void)device_->waitForFences(*fence_, VK_TRUE, UINT64_MAX);
    }
    signaled_.store(true, std::memory_order_release);
}

std::shared_ptr<GpuTicket> VulkanDevice::submitAsync(
    const std::function<void(const vk::raii::CommandBuffer&)>& record,
    std::vector<std::shared_ptr<const void>> keep_alive) const {
    auto ticket = std::make_shared<GpuTicket>();
    ticket->device_ = &device_;
    ticket->owner_ = this;
    ticket->fence_ = vk::raii::Fence(device_, vk::FenceCreateInfo{});

    AsyncSubmit entry;
    entry.ticket = ticket;
    entry.keep_alive = std::move(keep_alive);

    vk::CommandBufferAllocateInfo allocate_info{};
    allocate_info.commandPool = *transient_pool_;
    allocate_info.level = vk::CommandBufferLevel::ePrimary;
    allocate_info.commandBufferCount = 1;
    vk::CommandBuffer raw{};
    {
        // El pool se comparte entre hilos: grabar con el puesto (como submitOneTime).
        const std::lock_guard pool_lock(transient_mutex_);
        try {
            entry.commands.emplace(device_, allocate_info);
            const vk::raii::CommandBuffer& cmd = entry.commands->front();
            vk::CommandBufferBeginInfo begin_info{};
            begin_info.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
            cmd.begin(begin_info);
            record(cmd);
            cmd.end();
            raw = *cmd;
        } catch (...) {
            entry.commands.reset();  // con el pool aun puesto
            throw;
        }
    }

    vk::SubmitInfo submit_info{};
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &raw;
    try {
        const std::lock_guard queue_lock(queue_mutex_);
        graphics_queue_.submit(submit_info, *ticket->fence_);
    } catch (...) {
        const std::lock_guard pool_lock(transient_mutex_);
        entry.commands.reset();
        throw;
    }

    const std::lock_guard lock(async_mutex_);
    async_.push_back(std::move(entry));
    return ticket;
}

void VulkanDevice::releaseAsync(std::vector<AsyncSubmit>& finished) const {
    if (finished.empty()) return;
    {
        const std::lock_guard pool_lock(transient_mutex_);
        for (AsyncSubmit& f : finished) f.commands.reset();
    }
    // Lo mantenido vivo (staging, imagenes no adoptadas) se suelta fuera de
    // los cerrojos.
    finished.clear();
}

std::size_t VulkanDevice::collectAsync() const {
    std::vector<AsyncSubmit> finished;
    std::size_t remaining = 0;
    {
        const std::lock_guard lock(async_mutex_);
        if (async_.empty()) return 0;
        auto keep = std::stable_partition(async_.begin(), async_.end(),
                                          [](const AsyncSubmit& a) { return !a.ticket->done(); });
        finished.assign(std::make_move_iterator(keep), std::make_move_iterator(async_.end()));
        async_.erase(keep, async_.end());
        remaining = async_.size();
    }
    // Los lotes de subida, en otro hilo: devolver su staging y sus pools son
    // milisegundos. (Lo demas puede ser de un pool que usa este.)
    auto uploads = std::make_shared<std::vector<AsyncSubmit>>();
    for (AsyncSubmit& f : finished) {
        if (f.upload) uploads->push_back(std::move(f));
    }
    std::erase_if(finished, [](const AsyncSubmit& f) { return f.upload; });
    releaseAsync(finished);
    if (!uploads->empty()) runTask([uploads] { uploads->clear(); });
    return remaining;
}

std::size_t VulkanDevice::asyncInFlight() const {
    const std::lock_guard lock(async_mutex_);
    return async_.size();
}

void VulkanDevice::retireAfterGpu(std::vector<std::shared_ptr<const void>> resources) const {
    resources.erase(std::remove(resources.begin(), resources.end(), nullptr), resources.end());
    if (resources.empty()) return;
    if (*device_ == VK_NULL_HANDLE || deviceLostOccurred()) return;  // (sin GPU: se sueltan ya)
    auto ticket = std::make_shared<GpuTicket>();
    ticket->device_ = &device_;
    ticket->owner_ = this;
    ticket->fence_ = vk::raii::Fence(device_, vk::FenceCreateInfo{});
    // Un envio sin command buffers: solo su fence, que se senala cuando acaba
    // todo lo enviado antes a esta cola (los frames en vuelo que los usan).
    const vk::SubmitInfo empty{};
    {
        const std::lock_guard queue_lock(queue_mutex_);
        graphics_queue_.submit(empty, *ticket->fence_);
    }
    AsyncSubmit entry;
    entry.ticket = std::move(ticket);
    entry.keep_alive = std::move(resources);
    const std::lock_guard lock(async_mutex_);
    async_.push_back(std::move(entry));
}

// -----------------------------------------------------------------------------
// Tareas en segundo plano
// -----------------------------------------------------------------------------

void VulkanDevice::setTaskScheduler(TaskScheduler scheduler) {
    const std::lock_guard lock(task_mutex_);
    scheduler_ = std::move(scheduler);
}

void VulkanDevice::runTask(std::function<void()> task) const {
    if (!task) return;
    tasks_in_flight_.fetch_add(1);
    // La tarea (y lo que captura: imagenes, buffers...) se suelta ANTES de
    // avisar a drainTasks: si no, sus recursos Vulkan se destruirian despues
    // de que el dispositivo se apagara. Compartida por si el planificador
    // copia el envoltorio: la ejecuta y suelta la copia que corra.
    auto holder = std::make_shared<std::function<void()>>(std::move(task));
    std::function<void()> wrapped = [this, holder]() {
        try {
            std::function<void()> run = std::move(*holder);
            *holder = nullptr;
            if (run) run();
        } catch (const std::exception& e) {
            std::cerr << "[Vulkan] Una tarea en segundo plano fallo: " << e.what() << "\n";
        } catch (...) {
            std::cerr << "[Vulkan] Una tarea en segundo plano fallo.\n";
        }
        // Con el cerrojo puesto: drainTasks no puede seguir (ni destruir el
        // dispositivo) hasta que se suelte, y despues no se toca nada mas.
        const std::lock_guard lock(task_mutex_);
        tasks_in_flight_.fetch_sub(1);
        task_done_cv_.notify_all();
    };
    TaskScheduler scheduler;
    {
        const std::lock_guard lock(task_mutex_);
        scheduler = scheduler_;
        if (!scheduler) {
            if (!task_thread_.joinable()) {
                task_stop_ = false;
                task_thread_ = std::thread([this]() {
                    for (;;) {
                        std::function<void()> next;
                        {
                            std::unique_lock wait_lock(task_mutex_);
                            task_cv_.wait(wait_lock, [this]() { return task_stop_ || !tasks_.empty(); });
                            if (tasks_.empty()) return;  // task_stop_
                            next = std::move(tasks_.front());
                            tasks_.pop_front();
                        }
                        next();
                    }
                });
            }
            tasks_.push_back(std::move(wrapped));
        }
    }
    if (scheduler) {
        try {
            scheduler(wrapped);
        } catch (...) {
            // El planificador no la acepto (apagandose): aqui mismo (si ya
            // corrio en otro hilo, `holder` esta vacio y esa copia descuenta).
            if (*holder) wrapped();
        }
        return;
    }
    task_cv_.notify_one();
}

void VulkanDevice::drainTasks() const {
    std::unique_lock lock(task_mutex_);
    const bool drained = task_done_cv_.wait_for(lock, std::chrono::seconds(10),
                                                [this]() { return tasks_in_flight_.load() == 0; });
    if (!drained) {
        std::cerr << "[Vulkan] Quedan " << tasks_in_flight_.load()
                  << " tareas en segundo plano sin terminar (¿se apago antes el sistema de jobs?)\n";
    }
}

namespace {

// Pocos hilos: cada tarea es un modelo entero en memoria.
int defaultStreamingThreads() {
    int count = 3;
    if (const char* value = std::getenv("CRAMION_STREAM_THREADS")) {
        const int wanted = std::atoi(value);
        if (wanted > 0) count = std::min(wanted, 16);
    }
    const unsigned hardware = std::thread::hardware_concurrency();
    if (hardware > 1) count = std::min(count, static_cast<int>(hardware - 1));
    return std::max(count, 1);
}

}  // namespace

void VulkanDevice::runStreamingTask(std::function<void()> task) const {
    if (!task) return;
    tasks_in_flight_.fetch_add(1);
    // Como runTask: la tarea (y lo que captura) se suelta antes de avisar a
    // drainTasks.
    auto holder = std::make_shared<std::function<void()>>(std::move(task));
    std::function<void()> wrapped = [this, holder]() {
        try {
            std::function<void()> run = std::move(*holder);
            *holder = nullptr;
            if (run) run();
        } catch (const std::exception& e) {
            std::cerr << "[Vulkan] Una tarea de streaming fallo: " << e.what() << "\n";
        } catch (...) {
            std::cerr << "[Vulkan] Una tarea de streaming fallo.\n";
        }
        const std::lock_guard lock(task_mutex_);
        tasks_in_flight_.fetch_sub(1);
        task_done_cv_.notify_all();
    };
    bool parked = false;
    {
        const std::lock_guard lock(stream_mutex_);
        if (stream_threads_.empty()) {
            stream_active_ = defaultStreamingThreads();
            growStreamingThreads(stream_active_);
        }
        stream_tasks_.push_back(std::move(wrapped));
        parked = static_cast<int>(stream_threads_.size()) > stream_active_;
    }
    // Con hilos parados, a todos: uno solo podria despertar a uno parado.
    if (parked) {
        stream_cv_.notify_all();
    } else {
        stream_cv_.notify_one();
    }
}

void VulkanDevice::growStreamingThreads(int count) const {
    if (static_cast<int>(stream_threads_.size()) >= count) return;
    stream_stop_ = false;
    while (static_cast<int>(stream_threads_.size()) < count) {
        const int index = static_cast<int>(stream_threads_.size());
        stream_threads_.emplace_back([this, index]() {
            for (;;) {
                std::function<void()> next;
                {
                    std::unique_lock wait_lock(stream_mutex_);
                    stream_cv_.wait(wait_lock, [this, index]() {
                        return stream_stop_ || (!stream_tasks_.empty() && index < stream_active_);
                    });
                    if (stream_tasks_.empty()) return;  // stream_stop_
                    next = std::move(stream_tasks_.front());
                    stream_tasks_.pop_front();
                }
                next();
            }
        });
    }
}

void VulkanDevice::setStreamingThreads(int count) const {
    {
        const std::lock_guard lock(stream_mutex_);
        stream_active_ = count > 0 ? std::min(count, 16) : defaultStreamingThreads();
        growStreamingThreads(stream_active_);
    }
    stream_cv_.notify_all();
}

void VulkanDevice::stopStreamingThreads() {
    std::vector<std::thread> threads;
    {
        const std::lock_guard lock(stream_mutex_);
        stream_stop_ = true;
        threads.swap(stream_threads_);
    }
    stream_cv_.notify_all();
    // (Los hilos terminan lo que quede en la cola antes de salir.)
    for (std::thread& thread : threads) {
        if (thread.joinable()) thread.join();
    }
    const std::lock_guard lock(stream_mutex_);
    stream_stop_ = false;
}

void VulkanDevice::stopTaskThread() {
    {
        const std::lock_guard lock(task_mutex_);
        task_stop_ = true;
    }
    task_cv_.notify_all();
    if (task_thread_.joinable()) task_thread_.join();
    const std::lock_guard lock(task_mutex_);
    task_stop_ = false;
}

VulkanDevice::~VulkanDevice() {
    stopStreamingThreads();
    stopTaskThread();
}

// -----------------------------------------------------------------------------
// Cache de pipelines
// -----------------------------------------------------------------------------

namespace {

std::vector<char> readPipelineCacheFile(const std::filesystem::path& file) {
    std::vector<char> data;
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (in) {
        data.resize(static_cast<std::size_t>(in.tellg()));
        in.seekg(0);
        in.read(data.data(), static_cast<std::streamsize>(data.size()));
        if (!in) data.clear();
    }
    return data;
}

// Solo si la cabecera es de esta GPU y este driver (algunos drivers no
// toleran datos de otra).
bool pipelineCacheDataValid(const vk::PhysicalDeviceProperties& properties, const std::vector<char>& data) {
    struct Header {
        std::uint32_t length, version, vendor, device;
        std::uint8_t uuid[VK_UUID_SIZE];
    };
    if (data.size() <= sizeof(Header)) return false;
    Header h{};
    std::memcpy(&h, data.data(), sizeof(Header));
    return h.length >= sizeof(Header) && h.version == static_cast<std::uint32_t>(vk::PipelineCacheHeaderVersion::eOne) &&
           h.vendor == properties.vendorID && h.device == properties.deviceID &&
           std::memcmp(h.uuid, properties.pipelineCacheUUID.data(), VK_UUID_SIZE) == 0;
}

// Lo que ocupan los datos de una cache (sin copiarlos); 0 si no se sabe.
std::size_t pipelineCacheBytes(const vk::raii::Device& device, const vk::raii::PipelineCache& cache) {
    std::size_t bytes = 0;
    const VkResult result = device.getDispatcher()->vkGetPipelineCacheData(
        static_cast<VkDevice>(*device), static_cast<VkPipelineCache>(*cache), &bytes, nullptr);
    return result == VK_SUCCESS ? bytes : 0;
}

}  // namespace

void VulkanDevice::readPipelineCacheAhead(const std::filesystem::path& file) {
    pipeline_cache_ahead_file_ = file;
    pipeline_cache_ahead_ = std::async(std::launch::async, [file] { return readPipelineCacheFile(file); });
}

void VulkanDevice::loadPipelineCache(const std::filesystem::path& file) {
    try {
        waitPipelineCache();  // (la de antes)
    } catch (const std::exception&) {
    }
    pipeline_cache_file_ = file;
    pipeline_cache_trimmed_ = false;
    std::future<std::vector<char>> ahead;
    if (pipeline_cache_ahead_file_ == file) ahead = std::move(pipeline_cache_ahead_);
    pipeline_cache_ahead_ = {};
    const std::lock_guard lock(pipeline_cache_load_mutex_);
    pipeline_cache_loader_ = std::async(std::launch::async, [this, file, ahead = std::move(ahead)]() mutable {
        const std::vector<char> data = ahead.valid() ? ahead.get() : readPipelineCacheFile(file);
        bool valid = pipelineCacheDataValid(physical_device_.getProperties(), data);
        vk::PipelineCacheCreateInfo info{};
        if (valid) {
            info.initialDataSize = data.size();
            info.pInitialData = data.data();
        }
        try {
            pipeline_cache_ = vk::raii::PipelineCache(device_, info);
        } catch (const std::exception&) {
            pipeline_cache_ = vk::raii::PipelineCache(device_, vk::PipelineCacheCreateInfo{});
            valid = false;
        }
        {
            // Lo que el driver da de lo que acaba de leer: mientras no crezca, en el
            // disco ya esta todo.
            const std::lock_guard save_lock(pipeline_cache_save_mutex_);
            pipeline_cache_saved_ = valid ? pipelineCacheBytes(device_, pipeline_cache_) : 0;
        }
        std::cout << std::string("[Vulkan] Cache de pipelines: ") +
                         (valid ? "cargada\n" : "nueva (se compilan los shaders)\n");
    });
    pipeline_cache_loading_.store(true, std::memory_order_release);
}

void VulkanDevice::waitPipelineCache() const {
    if (!pipeline_cache_loading_.load(std::memory_order_acquire)) return;
    const std::lock_guard lock(pipeline_cache_load_mutex_);
    if (!pipeline_cache_loader_.valid()) return;  // (ya la espero otro hilo)
    pipeline_cache_loader_.wait();
    pipeline_cache_loading_.store(false, std::memory_order_release);
    pipeline_cache_loader_.get();  // (si fallo, aqui se sabe)
}

void VulkanDevice::savePipelineCache() const {
    if (pipeline_cache_file_.empty()) return;
    try {
        waitPipelineCache();
    } catch (const std::exception&) {
        return;
    }
    if (!*pipeline_cache_) return;
    const std::lock_guard lock(pipeline_cache_save_mutex_);
    try {
        // (Con los shaders de muchas versiones pasa de 100 MB: no se reescribe en
        // cada arranque y en cada cierre si no hay ninguno nuevo.)
        if (!pipeline_cache_trimmed_ && pipeline_cache_saved_ != 0 &&
            pipelineCacheBytes(device_, pipeline_cache_) == pipeline_cache_saved_) {
            return;
        }
        std::vector<std::uint8_t> data = pipeline_cache_.getData();
        const std::size_t ours = data.size();
        if (pipeline_cache_trimmed_) {
            // Se vacio por memoria baja: lo de ahora junto con lo que ya
            // estaba en el disco (si no, se perderia lo de antes del aviso).
            const std::vector<char> previous = readPipelineCacheFile(pipeline_cache_file_);
            if (pipelineCacheDataValid(physical_device_.getProperties(), previous)) {
                vk::PipelineCacheCreateInfo info{};
                info.initialDataSize = previous.size();
                info.pInitialData = previous.data();
                const vk::raii::PipelineCache merged(device_, info);
                merged.merge(*pipeline_cache_);
                data = merged.getData();
            }
        }
        std::error_code error;
        std::filesystem::create_directories(pipeline_cache_file_.parent_path(), error);
        // Primero a un temporal: si se corta, la cache anterior sigue sana.
        std::filesystem::path temp = pipeline_cache_file_;
        temp += ".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
            if (!out) return;
        }
        std::filesystem::rename(temp, pipeline_cache_file_, error);
        if (!error) pipeline_cache_saved_ = ours;
    } catch (const std::exception& e) {
        std::cerr << "[Vulkan] No se pudo guardar la cache de pipelines: " << e.what() << '\n';
    }
}

std::uint64_t VulkanDevice::trimPipelineCache() {
    if (pipeline_cache_loading_.load(std::memory_order_acquire) || !*pipeline_cache_) return 0;
    // Los pipelines se crean en el hilo principal (este), pero por si una
    // tarea en segundo plano la usara: con tareas en marcha no se toca (sin
    // esperarlas: drainTasks podia parar el juego hasta 10 s con un aviso
    // critico, y si no acababan se destruia igual). Ya se vaciara en otro aviso.
    if (tasksInFlight() > 0) return 0;
    std::uint64_t bytes = 0;
    try {
        bytes = pipeline_cache_.getData().size();
        if (bytes == 0) return 0;
        if (!pipeline_cache_file_.empty()) {
            savePipelineCache();
            pipeline_cache_trimmed_ = true;
        }
        pipeline_cache_ = vk::raii::PipelineCache(device_, vk::PipelineCacheCreateInfo{});
    } catch (const std::exception& e) {
        std::cerr << "[Vulkan] No se pudo vaciar la cache de pipelines: " << e.what() << '\n';
        return 0;
    }
    return bytes;
}

const vk::raii::PipelineCache& VulkanDevice::pipelineCache() const {
    waitPipelineCache();
    ++pipelines_created_;
    reportPipelines();
    return pipeline_cache_;
}

void VulkanDevice::setPipelineCallback(std::function<void(std::uint32_t)> callback) {
    pipeline_callback_thread_ = callback ? std::this_thread::get_id() : std::thread::id();
    pipeline_callback_ = std::move(callback);
}

void VulkanDevice::reportPipelines() const {
    if (pipeline_callback_thread_.load() == std::this_thread::get_id()) pipeline_callback_(pipelines_created_);
}

void VulkanDevice::shutdown() {
    // Primero las tareas en segundo plano (pueden estar creando recursos o
    // enviando copias), despues la GPU y lo que quedaba de los envios sin espera.
    drainTasks();
    stopStreamingThreads();
    stopTaskThread();
    waitIdle();
    {
        std::vector<AsyncSubmit> finished;
        {
            const std::lock_guard lock(async_mutex_);
            finished.swap(async_);
        }
        releaseAsync(finished);
    }
    // Despues de soltar los lotes de subida (devuelven sus tramos del anillo).
    destroyAllocator();
    savePipelineCache();
    pipeline_cache_ = nullptr;
    compat::shutdown();  // sus render passes y framebuffers, antes que el dispositivo

    transient_pool_ = nullptr;
    transfer_queue_ = nullptr;
    transfer_family_ = UINT32_MAX;
    present_queue_ = nullptr;
    graphics_queue_ = nullptr;
    device_ = nullptr;
    physical_device_ = nullptr;
    queue_families_ = {};
    device_name_.clear();
    depth_format_ = vk::Format::eUndefined;
    depth_clamp_supported_ = false;
    depth_bias_clamp_supported_ = false;
    api_version_ = 0;
}

bool VulkanDevice::videoMemory(std::uint64_t& used_bytes, std::uint64_t& budget_bytes) const {
    used_bytes = 0;
    budget_bytes = 0;
    if (!memory_budget_supported_) return false;
    const auto chain = physical_device_.getMemoryProperties2<vk::PhysicalDeviceMemoryProperties2,
                                                             vk::PhysicalDeviceMemoryBudgetPropertiesEXT>();
    const vk::PhysicalDeviceMemoryProperties& properties =
        chain.get<vk::PhysicalDeviceMemoryProperties2>().memoryProperties;
    const auto& budget = chain.get<vk::PhysicalDeviceMemoryBudgetPropertiesEXT>();
    for (std::uint32_t i = 0; i < properties.memoryHeapCount; ++i) {
        if (properties.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal) {
            used_bytes += budget.heapUsage[i];
            budget_bytes += budget.heapBudget[i];
        }
    }
    return budget_bytes > 0;
}

std::uint64_t VulkanDevice::reusableVideoMemory() const {
    if (allocator_ == nullptr) return 0;
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator_, &properties);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator_, budgets.data());
    // CRAMION_VRAM_DUMP=<archivo> (diagnostico): el mapa de la memoria, bloque a
    // bloque con sus huecos (JSON de VMA), cada 10 s.
    if (static const char* const dump = std::getenv("CRAMION_VRAM_DUMP"); dump != nullptr) {
        static std::chrono::steady_clock::time_point last{};
        if (const auto now = std::chrono::steady_clock::now(); now - last > std::chrono::seconds(10)) {
            last = now;
            char* text = nullptr;
            vmaBuildStatsString(allocator_, &text, VK_TRUE);
            if (text != nullptr) std::ofstream(dump, std::ios::binary) << text;
            vmaFreeStatsString(allocator_, text);
        }
    }
    std::uint64_t empty = 0;
    for (std::uint32_t i = 0; properties != nullptr && i < properties->memoryHeapCount; ++i) {
        if (!(properties->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
        const VmaStatistics& s = budgets[i].statistics;
        if (s.blockBytes > s.allocationBytes) empty += s.blockBytes - s.allocationBytes;
    }
    return empty;
}

}  // namespace cramion::gfx
