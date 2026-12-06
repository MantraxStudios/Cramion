#include "CramionFX/vk/VulkanInstance.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace cramion::gfx {
namespace {

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";

// Comprueba si un nombre esta presente en una lista de propiedades.
template <typename Properties, typename NameGetter>
bool contains(const std::vector<Properties>& list, const char* name, NameGetter get_name) {
    return std::any_of(list.begin(), list.end(), [&](const Properties& item) {
        return std::strcmp(get_name(item), name) == 0;
    });
}

// Variable de entorno encendida (no vacia y no "0").
bool envFlag(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}

}  // namespace

void VulkanInstance::initialize(const EngineInfo& info, const std::vector<std::string>& extra_extensions,
                                const std::vector<std::string>& optional_extensions) {
    validation_enabled_ = info.enable_validation;

    // 1) Version de la API: se usa la mas alta que soporte el loader, con tope
    //    en Vulkan 1.4. Un loader de Vulkan 1.0 (Android 7 y 8) no tiene
    //    vkEnumerateInstanceVersion y no acepta pedir mas que 1.0: el
    //    renderizador va entonces por el modo compatible.
    std::uint32_t loader_version = VK_API_VERSION_1_0;
    if (context_.getDispatcher()->vkEnumerateInstanceVersion != nullptr) {
        loader_version = context_.enumerateInstanceVersion();
    }
    if (loader_version < kMinimumApiVersion) {
        throw std::runtime_error("No hay Vulkan en este equipo (o el driver es demasiado antiguo).");
    }
    api_version_ = std::min(loader_version, static_cast<std::uint32_t>(VK_API_VERSION_1_4));

    // 2) Capas y extensiones.
    const std::vector<const char*> layers = selectLayers();
    std::vector<const char*> extensions = selectExtensions(extra_extensions, optional_extensions);

    // 2b) Validacion ampliada (solo con la validacion activa), para cazar
    //     DeviceLost y carreras entre pases:
    //     CRAMION_VK_SYNC_VALIDATION=1: validacion de sincronizacion (barreras
    //       que faltan o sobran, lecturas y escrituras que se pisan).
    //     CRAMION_VK_GPU_AV=1: validacion asistida por la GPU (accesos fuera
    //       de rango en los shaders, descriptores sin escribir). Muy lenta;
    //       reserva un set de descriptores (el ultimo) para la capa.
    //     Van en VkValidationFeaturesEXT (VK_EXT_validation_features, que da
    //     la propia capa de validacion).
    std::vector<vk::ValidationFeatureEnableEXT> validation_features;
    if (validation_enabled_) {
        const bool want_sync = envFlag("CRAMION_VK_SYNC_VALIDATION");
        const bool want_gpu_av = envFlag("CRAMION_VK_GPU_AV");
        if (want_sync || want_gpu_av) {
            // (La macro de C: el nombre de vulkan-hpp esta marcado como obsoleto,
            // lo sustituye VK_EXT_layer_settings, y daria un aviso.)
            const char* const features_extension = VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME;
            const std::string layer_name = kValidationLayer;
            const auto layer_extensions = context_.enumerateInstanceExtensionProperties(layer_name);
            const bool has_features =
                contains(layer_extensions, features_extension,
                         [](const vk::ExtensionProperties& p) { return p.extensionName.data(); });
            if (!has_features) {
                std::cout << "[Vulkan] La capa de validacion no trae VK_EXT_validation_features; "
                             "se ignoran CRAMION_VK_SYNC_VALIDATION y CRAMION_VK_GPU_AV.\n";
            } else {
                extensions.push_back(features_extension);
                if (want_sync) {
                    validation_features.push_back(vk::ValidationFeatureEnableEXT::eSynchronizationValidation);
                }
                if (want_gpu_av) {
                    validation_features.push_back(vk::ValidationFeatureEnableEXT::eGpuAssisted);
                    validation_features.push_back(vk::ValidationFeatureEnableEXT::eGpuAssistedReserveBindingSlot);
                }
                std::cout << "[Vulkan] Validacion ampliada:" << (want_sync ? " sincronizacion" : "")
                          << (want_gpu_av ? " GPU-AV" : "") << "\n";
            }
        }
    }
    enabled_extensions_.assign(extensions.begin(), extensions.end());

    // 3) Descripcion de la aplicacion.
    vk::ApplicationInfo app_info{};
    app_info.pApplicationName = info.app_name;
    app_info.applicationVersion = info.app_version;
    app_info.pEngineName = info.engine_name;
    app_info.engineVersion = info.engine_version;
    app_info.apiVersion = api_version_;

    vk::InstanceCreateInfo create_info{};
    create_info.pApplicationInfo = &app_info;
    create_info.setPEnabledLayerNames(layers);
    create_info.setPEnabledExtensionNames(extensions);
    vk::ValidationFeaturesEXT validation_features_info{};
    if (!validation_features.empty()) {
        validation_features_info.setEnabledValidationFeatures(validation_features);
        create_info.pNext = &validation_features_info;
    }

    instance_ = vk::raii::Instance(context_, create_info);

    // 4) Mensajero de depuracion (solo si la validacion sigue activa).
    if (validation_enabled_) {
        createDebugMessenger();
    }

    std::cout << "[Vulkan] Instancia creada (API "
              << VK_API_VERSION_MAJOR(api_version_) << '.'
              << VK_API_VERSION_MINOR(api_version_) << '.'
              << VK_API_VERSION_PATCH(api_version_) << ", validacion "
              << (validation_enabled_ ? "ON" : "OFF") << ")\n";
}

std::vector<const char*> VulkanInstance::selectLayers() {
    std::vector<const char*> layers;
    if (!validation_enabled_) {
        return layers;
    }

    const auto available = context_.enumerateInstanceLayerProperties();
    const bool has_validation = contains(available, kValidationLayer,
                                         [](const vk::LayerProperties& p) { return p.layerName.data(); });

    if (has_validation) {
        layers.push_back(kValidationLayer);
    } else {
        // No es un error fatal: simplemente se continua sin validacion.
        std::cout << "[Vulkan] Capa de validacion no disponible; se desactiva.\n";
        validation_enabled_ = false;
    }
    return layers;
}

bool VulkanInstance::extensionAvailable(const std::string& name) const {
    const auto available = context_.enumerateInstanceExtensionProperties();
    return contains(available, name.c_str(), [](const vk::ExtensionProperties& p) { return p.extensionName.data(); });
}

std::vector<const char*> VulkanInstance::selectExtensions(const std::vector<std::string>& extra,
                                                          const std::vector<std::string>& optional) {
    const auto available = context_.enumerateInstanceExtensionProperties();
    const auto has = [&](const char* name) {
        return contains(available, name,
                        [](const vk::ExtensionProperties& p) { return p.extensionName.data(); });
    };

    // Obligatorias para poder presentar en una ventana Win32.
#if defined(__ANDROID__)
    const char* required[] = {vk::KHRSurfaceExtensionName, vk::KHRAndroidSurfaceExtensionName};
#elif defined(__linux__)
    const char* required[] = {vk::KHRSurfaceExtensionName, "VK_KHR_xlib_surface"};
#else
    const char* required[] = {vk::KHRSurfaceExtensionName, vk::KHRWin32SurfaceExtensionName};
#endif

    std::vector<const char*> extensions;
    for (const char* name : required) {
        if (!has(name)) {
            throw std::runtime_error(std::string("Extension de instancia obligatoria ausente: ") + name);
        }
        extensions.push_back(name);
    }

    // Con un loader 1.0, las consultas de caracteristicas de 1.1 vienen en
    // esta extension (si esta).
    if (api_version_ < VK_API_VERSION_1_1 && has(vk::KHRGetPhysicalDeviceProperties2ExtensionName)) {
        extensions.push_back(vk::KHRGetPhysicalDeviceProperties2ExtensionName);
    }

    // Opcional: mensajes de depuracion legibles.
    if (validation_enabled_) {
        if (has(vk::EXTDebugUtilsExtensionName)) {
            extensions.push_back(vk::EXTDebugUtilsExtensionName);
        } else {
            std::cout << "[Vulkan] VK_EXT_debug_utils no disponible; se desactiva la validacion.\n";
            validation_enabled_ = false;
        }
    }
    // Sin la validacion: nombres de depuracion (pipelines, texturas, pases)
    // para las capturas de RenderDoc o Nsight con CRAMION_VK_DEBUG_NAMES=1,
    // solo si la extension esta (la traen los drivers y esas herramientas).
    debug_utils_enabled_ = validation_enabled_;
    if (!validation_enabled_ && envFlag("CRAMION_VK_DEBUG_NAMES")) {
        if (has(vk::EXTDebugUtilsExtensionName)) {
            extensions.push_back(vk::EXTDebugUtilsExtensionName);
            debug_utils_enabled_ = true;
            std::cout << "[Vulkan] Nombres de depuracion activos (VK_EXT_debug_utils, sin validacion).\n";
        } else {
            std::cout << "[Vulkan] CRAMION_VK_DEBUG_NAMES: VK_EXT_debug_utils no disponible; sin nombres.\n";
        }
    }

    // Opcional: espacios de color de la swapchain ademas de sRGB (salida
    // HDR10 / scRGB, DisplayOutput.h). No cambia nada si no se pide HDR.
    if (has(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME)) {
        extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    }

    // Las de OpenXR (el runtime del casco).
    for (const std::string& name : extra) {
        if (!has(name.c_str())) {
            std::cerr << "[Vulkan] OpenXR pide " << name << " y no esta disponible\n";
            continue;
        }
        if (std::none_of(extensions.begin(), extensions.end(), [&](const char* e) { return name == e; })) {
            extensions.push_back(name.c_str());
        }
    }
    // Las de compartir imagenes con un runtime de VR, si existen: el casco se
    // puede conectar despues (Play en VR) sin crear Vulkan otra vez.
    for (const std::string& name : optional) {
        if (has(name.c_str()) &&
            std::none_of(extensions.begin(), extensions.end(), [&](const char* e) { return name == e; })) {
            extensions.push_back(name.c_str());
        }
    }

    return extensions;
}

void VulkanInstance::createDebugMessenger() {
    using Severity = vk::DebugUtilsMessageSeverityFlagBitsEXT;
    using Type = vk::DebugUtilsMessageTypeFlagBitsEXT;

    vk::DebugUtilsMessengerCreateInfoEXT create_info{};
    create_info.messageSeverity = Severity::eWarning | Severity::eError;
    create_info.messageType = Type::eGeneral | Type::eValidation | Type::ePerformance;
    create_info.pfnUserCallback = &VulkanInstance::debugCallback;

    debug_messenger_ = vk::raii::DebugUtilsMessengerEXT(instance_, create_info);
}

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanInstance::debugCallback(
    vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
    vk::DebugUtilsMessageTypeFlagsEXT types,
    const vk::DebugUtilsMessengerCallbackDataEXT* data,
    void* user_data) {
    (void)types;
    (void)user_data;

    const char* level =
        (severity == vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) ? "ERROR" : "AVISO";

    std::cerr << "[Vulkan/" << level << "] " << (data->pMessage ? data->pMessage : "(sin mensaje)")
              << '\n';

    // VK_FALSE: no abortar la llamada que genero el mensaje.
    return VK_FALSE;
}

void VulkanInstance::shutdown() {
    debug_messenger_ = nullptr;
    instance_ = nullptr;
    validation_enabled_ = false;
}

}  // namespace cramion::gfx
