#include "CramionFX/vk/TemporalUpscalers.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "../core/CacheFolder.h"
#include "CramionFX/core/ContentHash.h"

#if defined(CRAMION_FSR3)
#include <ffx_api/ffx_api.h>
#include <ffx_api/ffx_api_loader.h>
#include <ffx_api/ffx_upscale.h>
#include <ffx_api/vk/ffx_api_vk.h>
#endif

#if defined(CRAMION_DLSS)
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_vk.h>
#include <nvsdk_ngx_helpers_dlssd_vk.h>
#endif

namespace cramion::gfx {

namespace {

#if defined(_WIN32)
std::filesystem::path exeFolder() {
    wchar_t buffer[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return std::filesystem::path(buffer).parent_path();
}
#endif

// Signo del jitter para cada SDK (+1 = el desplazamiento de la imagen tal
// cual). Se puede cambiar para depurar: CRAMION_UPSCALER_JITTER=-1.
float jitterSign() {
    const char* value = std::getenv("CRAMION_UPSCALER_JITTER");
    return value != nullptr && std::atof(value) < 0.0 ? -1.0f : 1.0f;
}

}  // namespace

// =============================================================================
// AMD FSR 3.1 (FidelityFX API)
// =============================================================================

#if defined(CRAMION_FSR3)

struct Fsr3Upscaler::Impl {
    HMODULE module = nullptr;
    ffxFunctions ffx{};
    ffxContext context = nullptr;
    bool ready = false;

    static void message(uint32_t type, const wchar_t* text) {
        const std::wstring w(text != nullptr ? text : L"");
        std::string s(w.begin(), w.end());
        std::cerr << "[FSR 3] " << (type == FFX_API_MESSAGE_TYPE_ERROR ? "Error: " : "Aviso: ") << s << "\n";
    }
};

namespace {

// FidelityFX pide todo a vkGetDeviceProcAddr, tambien nombres de extension
// que el nucleo de Vulkan ya trae con otro nombre (vkGetBufferMemoryRequirements2KHR)
// y funciones de depuracion opcionales: si llegaban nulas, se caia al
// llamarlas. Aqui: el nombre, el del nucleo sin el sufijo, el de la
// instancia, o una funcion vacia para lo opcional.
VkInstance g_ffx_instance = VK_NULL_HANDLE;

VKAPI_ATTR void VKAPI_CALL noOp() {}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ffxDeviceProcAddr(VkDevice device, const char* name) {
    if (PFN_vkVoidFunction f = vkGetDeviceProcAddr(device, name)) return f;
    const std::string n = name != nullptr ? name : "";
    for (const char* suffix : {"KHR", "EXT"}) {
        const std::size_t len = std::strlen(suffix);
        if (n.size() > len && n.compare(n.size() - len, len, suffix) == 0) {
            const std::string core = n.substr(0, n.size() - len);
            if (PFN_vkVoidFunction f = vkGetDeviceProcAddr(device, core.c_str())) return f;
        }
    }
    if (g_ffx_instance != VK_NULL_HANDLE) {
        if (PFN_vkVoidFunction f = vkGetInstanceProcAddr(g_ffx_instance, name)) return f;
    }
    static constexpr const char* kOptional[] = {"vkCmdBeginDebugUtilsLabelEXT", "vkCmdEndDebugUtilsLabelEXT",
                                                "vkSetDebugUtilsObjectNameEXT", "vkCmdWriteBufferMarkerAMD",
                                                "vkCmdWriteBufferMarker2AMD", "vkSetHdrMetadataEXT"};
    for (const char* optional : kOptional) {
        if (n == optional) return reinterpret_cast<PFN_vkVoidFunction>(&noOp);
    }
    std::cerr << "[FSR 3] Vulkan no tiene " << n << "\n";
    return nullptr;
}

}  // namespace

Fsr3Upscaler::Fsr3Upscaler() : impl_(std::make_unique<Impl>()) {}
Fsr3Upscaler::~Fsr3Upscaler() {
    destroy();
    if (impl_->module != nullptr) FreeLibrary(impl_->module);
}

bool Fsr3Upscaler::supported() {
    std::error_code e;
    return std::filesystem::exists(exeFolder() / "amd_fidelityfx_vk.dll", e);
}

bool Fsr3Upscaler::create(VkInstance instance, VkDevice device, VkPhysicalDevice physical_device, std::uint32_t max_render_width,
                          std::uint32_t max_render_height, std::uint32_t output_width, std::uint32_t output_height,
                          std::string& error) {
    Impl& d = *impl_;
    destroy();
    if (d.module == nullptr) {
        d.module = LoadLibraryW((exeFolder() / "amd_fidelityfx_vk.dll").c_str());
        if (d.module == nullptr) {
            error = "falta amd_fidelityfx_vk.dll junto al ejecutable";
            return false;
        }
        ffxLoadFunctions(&d.ffx, d.module);
        if (d.ffx.CreateContext == nullptr || d.ffx.Dispatch == nullptr || d.ffx.DestroyContext == nullptr) {
            error = "amd_fidelityfx_vk.dll no tiene la API de FidelityFX";
            return false;
        }
    }
    ffxCreateBackendVKDesc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    backend.vkDevice = device;
    backend.vkPhysicalDevice = physical_device;
    g_ffx_instance = instance;
    backend.vkDeviceProcAddr = ffxDeviceProcAddr;

    ffxCreateContextDescUpscale desc{};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    desc.header.pNext = &backend.header;
    // Color HDR lineal sin exponer (la auto-exposicion del motor va despues):
    // FSR calcula su propia exposicion para decidir la historia.
    desc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE |
                 FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
    desc.maxRenderSize = FfxApiDimensions2D{max_render_width, max_render_height};
    desc.maxUpscaleSize = FfxApiDimensions2D{output_width, output_height};
    desc.fpMessage = &Impl::message;
    const ffxReturnCode_t result = d.ffx.CreateContext(&d.context, &desc.header, nullptr);
    if (result != FFX_API_RETURN_OK) {
        d.context = nullptr;
        error = "ffxCreateContext devolvio " + std::to_string(result);
        return false;
    }
    d.ready = true;
    std::cout << "[FSR 3] Listo: " << max_render_width << "x" << max_render_height << " -> " << output_width << "x"
              << output_height << "\n";
    return true;
}

void Fsr3Upscaler::destroy() {
    Impl& d = *impl_;
    if (d.context != nullptr && d.ffx.DestroyContext != nullptr) d.ffx.DestroyContext(&d.context, nullptr);
    d.context = nullptr;
    d.ready = false;
}

bool Fsr3Upscaler::ready() const { return impl_->ready; }

namespace {

FfxApiResource ffxImage(const UpscaleImage& image, uint32_t state, bool storage) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = image.format;
    info.extent = VkExtent3D{image.width, image.height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    return ffxApiGetResourceVK(reinterpret_cast<void*>(image.image), ffxApiGetImageResourceDescriptionVK(image.image, info, 0),
                               state);
}

}  // namespace

bool Fsr3Upscaler::dispatch(const UpscaleDispatch& in) {
    Impl& d = *impl_;
    if (!d.ready) return false;
    ffxDispatchDescUpscale desc{};
    desc.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    desc.commandList = in.command_buffer;
    desc.color = ffxImage(in.color, FFX_API_RESOURCE_STATE_COMPUTE_READ, false);
    desc.depth = ffxImage(in.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ, false);
    desc.motionVectors = ffxImage(in.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ, false);
    desc.output = ffxImage(in.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS, true);
    // Transparentes (VFX, particulas...): sin vectores de movimiento propios.
    // Con la mascara FSR 3 confia menos en la historia alli (sin estela).
    if (in.reactive.image != VK_NULL_HANDLE) {
        desc.reactive = ffxImage(in.reactive, FFX_API_RESOURCE_STATE_COMPUTE_READ, false);
        desc.transparencyAndComposition = ffxImage(in.reactive, FFX_API_RESOURCE_STATE_COMPUTE_READ, false);
    }
    const float sign = jitterSign();
    desc.jitterOffset = FfxApiFloatCoords2D{in.jitter_x * sign, in.jitter_y * sign};
    // Del pixel actual al del frame anterior, en pixeles internos.
    desc.motionVectorScale = FfxApiFloatCoords2D{-static_cast<float>(in.render_width), -static_cast<float>(in.render_height)};
    desc.renderSize = FfxApiDimensions2D{in.render_width, in.render_height};
    desc.upscaleSize = FfxApiDimensions2D{in.output.width, in.output.height};
    desc.enableSharpening = false;  // la nitidez es la del motor (RCAS)
    desc.frameTimeDelta = std::clamp(in.frame_ms, 0.1f, 100.0f);
    desc.preExposure = 1.0f;
    desc.reset = in.reset;
    desc.cameraNear = in.near_plane;
    desc.cameraFar = in.far_plane;
    desc.cameraFovAngleVertical = in.fov_y;
    desc.viewSpaceToMetersFactor = 1.0f;
    const ffxReturnCode_t result = d.ffx.Dispatch(&d.context, &desc.header);
    if (result != FFX_API_RETURN_OK) {
        std::cerr << "[FSR 3] ffxDispatch devolvio " << result << "\n";
        return false;
    }
    return true;
}

#else  // sin FSR 3

struct Fsr3Upscaler::Impl {};
Fsr3Upscaler::Fsr3Upscaler() : impl_(std::make_unique<Impl>()) {}
Fsr3Upscaler::~Fsr3Upscaler() = default;
bool Fsr3Upscaler::supported() { return false; }
bool Fsr3Upscaler::create(VkInstance, VkDevice, VkPhysicalDevice, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                          std::string& error) {
    error = "el motor se compilo sin FSR 3";
    return false;
}
void Fsr3Upscaler::destroy() {}
bool Fsr3Upscaler::ready() const { return false; }
bool Fsr3Upscaler::dispatch(const UpscaleDispatch&) { return false; }

#endif

// =============================================================================
// NVIDIA DLSS 4 (NGX)
// =============================================================================

UpscaleQuality DlssUpscaler::modeFor(UpscaleQuality quality, float ratio) {
    if (quality != UpscaleQuality::Custom) return quality;
    return ratio >= 0.99f   ? UpscaleQuality::Native
           : ratio >= 0.62f ? UpscaleQuality::Quality
           : ratio >= 0.55f ? UpscaleQuality::Balanced
           : ratio >= 0.45f ? UpscaleQuality::Performance
                            : UpscaleQuality::UltraPerformance;
}

const char* DlssUpscaler::modeName(UpscaleQuality mode) {
    switch (mode) {
        case UpscaleQuality::Native: return "DLAA";
        case UpscaleQuality::Quality: return "Calidad";
        case UpscaleQuality::Balanced: return "Equilibrado";
        case UpscaleQuality::Performance: return "Rendimiento";
        case UpscaleQuality::UltraPerformance: return "Ultra rendimiento";
        case UpscaleQuality::Custom: break;
    }
    return "?";
}

#if defined(CRAMION_DLSS)

namespace {

NVSDK_NGX_PerfQuality_Value ngxMode(UpscaleQuality mode) {
    switch (mode) {
        case UpscaleQuality::Native: return NVSDK_NGX_PerfQuality_Value_DLAA;
        case UpscaleQuality::Quality: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
        case UpscaleQuality::Balanced: return NVSDK_NGX_PerfQuality_Value_Balanced;
        case UpscaleQuality::Performance: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
        case UpscaleQuality::UltraPerformance: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
        case UpscaleQuality::Custom: break;
    }
    return NVSDK_NGX_PerfQuality_Value_MaxQuality;
}

// NGX_DLSS_GET_OPTIMAL_SETTINGS de nvsdk_ngx_helpers.h (esa cabecera incluye
// las de D3D y CUDA, que no se descargan): la resolucion optima del modo y el
// rango de la dinamica, del callback que NGX deja en los parametros de
// capacidades.
NVSDK_NGX_Result dlssOptimalSettings(NVSDK_NGX_Parameter* parameters, unsigned int output_width,
                                     unsigned int output_height, NVSDK_NGX_PerfQuality_Value mode,
                                     DlssRenderRange& range) {
    void* callback = nullptr;
    NVSDK_NGX_Parameter_GetVoidPointer(parameters, NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback, &callback);
    if (callback == nullptr) return NVSDK_NGX_Result_FAIL_OutOfDate;
    NVSDK_NGX_Parameter_SetUI(parameters, NVSDK_NGX_Parameter_Width, output_width);
    NVSDK_NGX_Parameter_SetUI(parameters, NVSDK_NGX_Parameter_Height, output_height);
    NVSDK_NGX_Parameter_SetI(parameters, NVSDK_NGX_Parameter_PerfQualityValue, mode);
    NVSDK_NGX_Parameter_SetI(parameters, NVSDK_NGX_Parameter_RTXValue, 0);
    const NVSDK_NGX_Result result =
        reinterpret_cast<PFN_NVSDK_NGX_DLSS_GetOptimalSettingsCallback>(callback)(parameters);
    if (NVSDK_NGX_FAILED(result)) return result;
    NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_OutWidth, &range.optimal_width);
    NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_OutHeight, &range.optimal_height);
    range.max_width = range.min_width = range.optimal_width;
    range.max_height = range.min_height = range.optimal_height;
    NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Width, &range.max_width);
    NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Height, &range.max_height);
    NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Width, &range.min_width);
    NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Height, &range.min_height);
    return result;
}

// Identificador del proyecto para NGX (motor propio: ENGINE_TYPE_CUSTOM).
constexpr const char* kProjectId = "6c1b8f2e-3d4a-4e8b-9a61-c7a3910e0001";

NVSDK_NGX_FeatureCommonInfo& featureInfo() {
    static std::wstring folder;
    static const wchar_t* paths[1] = {nullptr};
    static NVSDK_NGX_FeatureCommonInfo info{};
#if defined(_WIN32)
    folder = exeFolder().wstring();
#endif
    paths[0] = folder.c_str();
    info.PathListInfo.Path = paths;
    info.PathListInfo.Length = 1;
    return info;
}

// Las dos de NGX que usa el motor: DLSS (y DLAA) y Ray Reconstruction.
constexpr NVSDK_NGX_Feature kNgxFeatures[] = {NVSDK_NGX_Feature_SuperSampling, NVSDK_NGX_Feature_RayReconstruction};

NVSDK_NGX_FeatureDiscoveryInfo discoveryInfo(NVSDK_NGX_Feature feature) {
    NVSDK_NGX_FeatureDiscoveryInfo info{};
    info.SDKVersion = NVSDK_NGX_Version_API;
    info.FeatureID = feature;
    info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    info.Identifier.v.ProjectDesc.ProjectId = kProjectId;
    info.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
    info.Identifier.v.ProjectDesc.EngineVersion = "1.2";
    static std::wstring data_path = std::filesystem::temp_directory_path().wstring();
    info.ApplicationDataPath = data_path.c_str();
    info.FeatureInfo = &featureInfo();
    return info;
}

std::string ngxError(NVSDK_NGX_Result result) {
    char text[32];
    std::snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(result));
    return text;
}

// --- Las extensiones de Vulkan que pide NGX ---
// Preguntarlas carga el nucleo de NGX, comprueba su firma y mira los ajustes del
// controlador: decimas de segundo en cada arranque para una lista que solo cambia con el
// controlador, la grafica o las DLL de DLSS del juego. Se guarda en el disco con todo eso
// de clave. A la semana se pregunta otra vez, y tambien si DLSS no arranca: NVIDIA puede
// cambiar sus modelos sin cambiar de controlador. CRAMION_DLSS_CACHE: CacheFolders.

void appendFile(std::string& key, const std::filesystem::path& file) {
    std::error_code e;
    const std::uintmax_t size = std::filesystem::file_size(file, e);
    const auto time = std::filesystem::last_write_time(file, e);
    key += e ? std::string("no ") : std::to_string(size) + ' ' + std::to_string(time.time_since_epoch().count()) + ' ';
}

// De que controlador y que DLL es la respuesta. Vacia: no se sabe (no se guarda).
std::string ngxIdentity() {
#if defined(_WIN32)
    wchar_t folder[MAX_PATH] = {};
    DWORD bytes = sizeof(folder);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore", L"FullPath", RRF_RT_REG_SZ,
                     nullptr, folder, &bytes) != ERROR_SUCCESS) {
        return {};
    }
    const std::filesystem::path library = std::filesystem::path(folder) / L"_nvngx.dll";
    std::error_code e;
    if (!std::filesystem::exists(library, e)) return {};
    // (La carpeta es otra en cada version del controlador.)
    std::string key = "1 " + std::to_string(static_cast<unsigned>(NVSDK_NGX_Version_API)) + ' ' +
                      std::to_string(core::hashBytes(folder, std::wcslen(folder) * sizeof(wchar_t), 0)) + ' ';
    appendFile(key, library);
    appendFile(key, exeFolder() / "nvngx_dlss.dll");
    appendFile(key, exeFolder() / "nvngx_dlssd.dll");
    return key;
#else
    return {};
#endif
}

std::filesystem::path extensionsFile(const std::string& key) {
    static const std::filesystem::path folder = [] {
        core::CacheFolders folders("CRAMION_DLSS_CACHE");
        if (const char* local = std::getenv("LOCALAPPDATA"); local != nullptr && *local != '\0') {
            folders.setOwn(std::filesystem::path(local) / "Cramion" / "Cache" / "Dlss");
        }
        return folders.own();
    }();
    if (folder.empty() || key.empty()) return {};
    return core::cacheFileName(folder, core::hashBytes(key.data(), key.size(), 0), ".txt");
}

// El archivo: la clave, una extension por linea y un punto al final.
bool readExtensions(const std::string& key, std::vector<std::string>& names) {
    const std::filesystem::path file = extensionsFile(key);
    if (file.empty()) return false;
    std::error_code e;
    const auto time = std::filesystem::last_write_time(file, e);
    if (e || std::filesystem::file_time_type::clock::now() - time > std::chrono::hours(24 * 7)) return false;
    std::vector<std::uint8_t> bytes;
    if (!core::readCacheFile(file, key.size() + 3, bytes)) return false;
    std::vector<std::string> lines;
    std::string line;
    for (const std::uint8_t c : bytes) {
        if (c == '\n') {
            lines.push_back(std::move(line));
            line.clear();
        } else {
            line += static_cast<char>(c);
        }
    }
    if (lines.size() < 2 || lines.front() != key || lines.back() != ".") return false;
    names.assign(std::make_move_iterator(lines.begin() + 1), std::make_move_iterator(lines.end() - 1));
    return true;
}

void writeExtensions(const std::string& key, const std::vector<std::string>& names) {
    const std::filesystem::path file = extensionsFile(key);
    if (file.empty()) return;
    std::string text = key + '\n';
    for (const std::string& name : names) text += name + '\n';
    text += ".\n";
    (void)core::writeCacheFile(file, std::vector<std::uint8_t>(text.begin(), text.end()));
}

// La respuesta vale para otra vez: NGX las dio, o dijo que esta grafica no lo tiene.
bool lasting(NVSDK_NGX_Result result) {
    return NVSDK_NGX_SUCCEED(result) || result == NVSDK_NGX_Result_FAIL_FeatureNotSupported;
}

void addNames(std::vector<std::string>& names, const VkExtensionProperties* properties, std::uint32_t count) {
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::string name = properties[i].extensionName;
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
}

std::string instanceKey() {
    const std::string identity = ngxIdentity();
    return identity.empty() ? identity : "instancia " + identity;
}

std::vector<VkPhysicalDevice> nvidiaGpus(VkInstance instance) {
    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> gpus(count);
    vkEnumeratePhysicalDevices(instance, &count, gpus.data());
    gpus.resize(count);
    std::erase_if(gpus, [](VkPhysicalDevice gpu) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        return props.vendorID != 0x10DE;
    });
    return gpus;
}

std::string deviceKey(const std::vector<VkPhysicalDevice>& gpus) {
    const std::string identity = ngxIdentity();
    if (identity.empty()) return identity;
    std::string key = "dispositivo " + identity;
    for (const VkPhysicalDevice gpu : gpus) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        key += std::to_string(props.deviceID) + ' ' + std::to_string(props.driverVersion) + ' ';
    }
    return key;
}

// DLSS no arranco con las extensiones guardadas: la proxima vez se preguntan. (Con la lista
// vacia no: esta grafica no lo tiene.)
void forgetExtensions(VkInstance instance) {
    for (const std::string& key : {instanceKey(), deviceKey(nvidiaGpus(instance))}) {
        std::vector<std::string> names;
        if (!readExtensions(key, names) || names.empty()) continue;
        std::error_code e;
        std::filesystem::remove(extensionsFile(key), e);
    }
}

}  // namespace

struct DlssUpscaler::Impl {
    VkDevice device = VK_NULL_HANDLE;
    bool initialized = false;
    bool available = false;
    NVSDK_NGX_Parameter* parameters = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    std::wstring logs;
    // La feature creada: su resolucion interna maxima, su modo y el rango
    // dinamico de ese modo (fits).
    std::uint32_t max_width = 0;
    std::uint32_t max_height = 0;
    UpscaleQuality mode = UpscaleQuality::Native;
    DlssRenderRange range{};
    std::string last_error;
    std::uint32_t failures = 0;
    // Ray Reconstruction: sus propios parametros (los de crear y evaluar no se
    // mezclan con los de DLSS) y la medida exacta con la que se creo.
    bool rr_available = false;
    std::string rr_status = "sin iniciar";
    NVSDK_NGX_Parameter* rr_parameters = nullptr;
    NVSDK_NGX_Handle* rr_feature = nullptr;
    std::uint32_t rr_render_width = 0;
    std::uint32_t rr_render_height = 0;
    std::uint32_t rr_output_width = 0;
    std::uint32_t rr_output_height = 0;
    UpscaleQuality rr_mode = UpscaleQuality::Native;
    std::uint32_t rr_failures = 0;

    // start: su hilo escribe todo lo de arriba y nadie lo toca hasta wait().
    std::atomic<bool> starting{false};
    std::atomic<bool> started{false};  // su hilo ya acabo (falta recogerlo)
    std::mutex starting_mutex;
    std::thread starter;
    void wait() {
        if (!starting.load(std::memory_order_acquire)) return;
        const std::lock_guard lock(starting_mutex);
        if (starter.joinable()) starter.join();
        starting.store(false, std::memory_order_release);
    }

    bool open(VkInstance instance, VkPhysicalDevice physical_device, VkDevice device,
              const std::filesystem::path& logs_folder, std::string& error);
    void close();
    void releaseFeature();
    void releaseRayReconstruction();
};

namespace {

NVSDK_NGX_Resource_VK ngxResource(const UpscaleImage& image, bool read_write) {
    VkImageSubresourceRange range{};
    range.aspectMask = image.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    range.levelCount = 1;
    range.layerCount = 1;
    return NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, range, image.format, image.width,
                                                  image.height, read_write);
}

}  // namespace

DlssUpscaler::DlssUpscaler() : impl_(std::make_unique<Impl>()) {}
DlssUpscaler::~DlssUpscaler() { shutdown(); }

bool DlssUpscaler::compiled() { return true; }

std::vector<std::string> DlssUpscaler::instanceExtensions() {
    std::vector<std::string> out;
    const std::string key = instanceKey();
    if (readExtensions(key, out)) return out;
    bool keep = true;
    for (const NVSDK_NGX_Feature feature : kNgxFeatures) {
        NVSDK_NGX_FeatureDiscoveryInfo info = discoveryInfo(feature);
        std::uint32_t count = 0;
        VkExtensionProperties* properties = nullptr;
        const NVSDK_NGX_Result result =
            NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&info, &count, &properties);
        if (NVSDK_NGX_SUCCEED(result)) addNames(out, properties, count);
        keep = keep && lasting(result);
    }
    if (keep) writeExtensions(key, out);
    return out;
}

std::vector<std::string> DlssUpscaler::deviceExtensions(VkInstance instance) {
    std::vector<std::string> out;
    const std::vector<VkPhysicalDevice> gpus = nvidiaGpus(instance);
    if (gpus.empty()) return out;  // solo NVIDIA
    const std::string key = deviceKey(gpus);
    if (readExtensions(key, out)) return out;
    bool keep = true;
    for (const VkPhysicalDevice gpu : gpus) {
        for (const NVSDK_NGX_Feature feature : kNgxFeatures) {
            NVSDK_NGX_FeatureDiscoveryInfo info = discoveryInfo(feature);
            std::uint32_t count = 0;
            VkExtensionProperties* properties = nullptr;
            const NVSDK_NGX_Result result =
                NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(instance, gpu, &info, &count, &properties);
            if (NVSDK_NGX_SUCCEED(result)) addNames(out, properties, count);
            keep = keep && lasting(result);
        }
    }
    if (keep) writeExtensions(key, out);
    return out;
}

bool DlssUpscaler::initialize(VkInstance instance, VkPhysicalDevice physical_device, VkDevice device,
                              const std::filesystem::path& logs_folder, std::string& error) {
    shutdown();
    return impl_->open(instance, physical_device, device, logs_folder, error);
}

void DlssUpscaler::start(VkInstance instance, VkPhysicalDevice physical_device, VkDevice device,
                         const std::filesystem::path& logs_folder) {
    shutdown();
    Impl& d = *impl_;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_device, &props);
    if (props.vendorID != 0x10DE) {
        std::cout << "[DLSS] No disponible: DLSS necesita una GPU NVIDIA RTX\n";
        return;
    }
    const std::lock_guard lock(d.starting_mutex);
    d.started.store(false, std::memory_order_release);
    d.starting.store(true, std::memory_order_release);
    d.starter = std::thread([&d, instance, physical_device, device, logs_folder] {
        std::string error;
        bool opened = false;
        try {
            opened = d.open(instance, physical_device, device, logs_folder, error);
        } catch (const std::exception& e) {
            error = e.what();
            d.close();
        }
        if (!opened) {
            std::cout << "[DLSS] No disponible: " + error + "\n";
            forgetExtensions(instance);
        }
        d.started.store(true, std::memory_order_release);
    });
}

bool DlssUpscaler::starting() const {
    return impl_->starting.load(std::memory_order_acquire) && !impl_->started.load(std::memory_order_acquire);
}

bool DlssUpscaler::Impl::open(VkInstance instance, VkPhysicalDevice physical_device, VkDevice new_device,
                              const std::filesystem::path& logs_folder, std::string& error) {
    Impl& d = *this;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_device, &props);
    if (props.vendorID != 0x10DE) {
        error = "DLSS necesita una GPU NVIDIA RTX";
        return false;
    }
    std::error_code e;
    std::filesystem::create_directories(logs_folder, e);
    d.logs = logs_folder.wstring();
    const NVSDK_NGX_Result init = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.2", d.logs.c_str(), instance, physical_device, new_device,
        vkGetInstanceProcAddr, vkGetDeviceProcAddr, &featureInfo(), NVSDK_NGX_Version_API);
    if (NVSDK_NGX_FAILED(init)) {
        error = "NGX no se pudo iniciar (" + ngxError(init) + "): controlador sin DLSS o GPU no RTX";
        return false;
    }
    d.initialized = true;
    d.device = new_device;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&d.parameters)) || d.parameters == nullptr) {
        error = "NGX no dio sus parametros";
        close();
        return false;
    }
    int has_dlss = 0;
    int needs_driver = 0;
    NVSDK_NGX_Parameter_GetI(d.parameters, NVSDK_NGX_Parameter_SuperSampling_Available, &has_dlss);
    NVSDK_NGX_Parameter_GetI(d.parameters, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs_driver);
    if (has_dlss == 0) {
        error = needs_driver != 0 ? "DLSS necesita un controlador de NVIDIA mas nuevo" : "esta GPU no tiene DLSS (hace falta una RTX)";
        close();
        return false;
    }
    d.available = true;
    std::cout << "[DLSS] Disponible en " + std::string(props.deviceName) + "\n";

    // Ray Reconstruction: aparte (otra DLL, otro minimo de controlador). Sin el
    // se queda DLSS y el path tracing en tiempo real no se ofrece.
    int has_rr = 0;
    int rr_driver = 0;
    int rr_result = 0;
    NVSDK_NGX_Parameter_GetI(d.parameters, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &has_rr);
    NVSDK_NGX_Parameter_GetI(d.parameters, NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver, &rr_driver);
    NVSDK_NGX_Parameter_GetI(d.parameters, NVSDK_NGX_Parameter_SuperSamplingDenoising_FeatureInitResult, &rr_result);
    if (has_rr == 0) {
        d.rr_status = rr_driver != 0 ? "necesita un controlador de NVIDIA mas nuevo"
                                     : "no esta (falta nvngx_dlssd.dll junto al .exe, o la GPU no lo tiene; " +
                                           ngxError(static_cast<NVSDK_NGX_Result>(rr_result)) + ")";
    } else if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetCapabilityParameters(&d.rr_parameters)) ||
               d.rr_parameters == nullptr) {
        d.rr_parameters = nullptr;
        d.rr_status = "NGX no dio sus parametros";
    } else {
        d.rr_available = true;
        d.rr_status = "disponible";
    }
    std::cout << "[DLSS] Ray Reconstruction: " + d.rr_status + "\n";
    return true;
}

bool DlssUpscaler::available() const {
    impl_->wait();
    return impl_->available;
}

bool DlssUpscaler::renderRange(UpscaleQuality quality, float ratio, std::uint32_t output_width,
                               std::uint32_t output_height, DlssRenderRange& range) const {
    impl_->wait();
    const Impl& d = *impl_;
    range = DlssRenderRange{};
    if (!d.available || d.parameters == nullptr || output_width == 0 || output_height == 0) return false;
    // (Escribe Width/Height/PerfQualityValue en los parametros: se pregunta
    // justo antes de crear la feature, que los vuelve a poner.)
    DlssRenderRange r{};
    const NVSDK_NGX_Result result =
        dlssOptimalSettings(d.parameters, output_width, output_height, ngxMode(modeFor(quality, ratio)), r);
    if (NVSDK_NGX_FAILED(result) || r.optimal_width == 0 || r.optimal_height == 0) return false;
    // Un DLL antiguo sin rango dinamico: solo la optima.
    if (r.max_width == 0 || r.max_height == 0) {
        r.max_width = r.optimal_width;
        r.max_height = r.optimal_height;
    }
    if (r.min_width == 0 || r.min_height == 0) {
        r.min_width = r.optimal_width;
        r.min_height = r.optimal_height;
    }
    range = r;
    return true;
}

bool DlssUpscaler::chooseMode(UpscaleQuality quality, float ratio, std::uint32_t output_width, std::uint32_t output_height,
                              std::uint32_t render_width, std::uint32_t render_height, UpscaleQuality& mode) const {
    mode = modeFor(quality, ratio);
    DlssRenderRange range{};
    // Sin rango de NGX (DLL antiguo): a la medida.
    if (!renderRange(mode, 1.0f, output_width, output_height, range)) return false;
    if (range.contains(render_width, render_height)) return true;
    const float current = static_cast<float>(render_width) / static_cast<float>(std::max(output_width, 1u));
    bool found = false;
    float best = 0.0f;
    for (const UpscaleQuality m : {UpscaleQuality::Native, UpscaleQuality::Quality, UpscaleQuality::Balanced,
                                   UpscaleQuality::Performance, UpscaleQuality::UltraPerformance}) {
        DlssRenderRange r{};
        if (!renderRange(m, 1.0f, output_width, output_height, r) || !r.contains(render_width, render_height)) continue;
        const float distance =
            std::abs(static_cast<float>(r.optimal_width) / static_cast<float>(output_width) - current);
        if (!found || distance < best) {
            found = true;
            best = distance;
            mode = m;
        }
    }
    return found;
}

bool DlssUpscaler::createFeature(VkCommandBuffer command_buffer, std::uint32_t render_width, std::uint32_t render_height,
                                 std::uint32_t output_width, std::uint32_t output_height, UpscaleQuality quality,
                                 float ratio, bool exact, std::string& error) {
    impl_->wait();
    Impl& d = *impl_;
    releaseFeature();
    if (!d.available) {
        error = "DLSS no esta disponible";
        return false;
    }
    const UpscaleQuality chosen = modeFor(quality, ratio);
    const NVSDK_NGX_PerfQuality_Value mode = ngxMode(chosen);
    // Rango dinamico del modo: la feature se crea con la maxima que se va a
    // usar (la de las imagenes) sin pasarse de la del modo; cada frame va un
    // subrectangulo dentro del rango (fits). Antes se creaba DLAA a la
    // resolucion de pantalla y, cuando el presupuesto adaptativo bajaba la
    // interna (87 %), NGX no evaluaba ningun frame (0xBAD00005): pantalla negra.
    // A la medida (exact): sin rango, solo se evalua a esa interna.
    DlssRenderRange range{};
    if (!exact) renderRange(chosen, 1.0f, output_width, output_height, range);
    std::uint32_t width = render_width;
    std::uint32_t height = render_height;
    if (range.known()) {
        width = std::min(std::max(width, range.min_width), range.max_width);
        height = std::min(std::max(height, range.min_height), range.max_height);
    }
    // DLSS 4: el modelo transformer K en todos los modos. M y L (DLSS 4.5)
    // cuestan bastante mas en las RTX 20/30: con ellos DLSS daba menos FPS.
    for (const char* preset :
         {NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
          NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
          NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance}) {
        NVSDK_NGX_Parameter_SetUI(d.parameters, preset, NVSDK_NGX_DLSS_Hint_Render_Preset_K);
    }
    NVSDK_NGX_DLSS_Create_Params create{};
    create.Feature.InWidth = width;
    create.Feature.InHeight = height;
    create.Feature.InTargetWidth = output_width;
    create.Feature.InTargetHeight = output_height;
    create.Feature.InPerfQualityValue = mode;
    create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                  NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    // Sin esto NGX se guarda la memoria de video del modo que se suelta: al
    // cambiar de DLSS a Ray Reconstruction (o de calidad) se iba sumando.
    NVSDK_NGX_Parameter_SetI(d.parameters, NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, 1);
    const NVSDK_NGX_Result result =
        NGX_VULKAN_CREATE_DLSS_EXT1(d.device, command_buffer, 1, 1, &d.feature, d.parameters, &create);
    if (NVSDK_NGX_FAILED(result)) {
        d.feature = nullptr;
        error = "no se pudo crear DLSS (" + ngxError(result) + ")";
        return false;
    }
    d.max_width = width;
    d.max_height = height;
    d.mode = chosen;
    d.range = range;
    d.failures = 0;
    d.last_error.clear();
    std::cout << "[DLSS] " << modeName(chosen) << " " << width << "x" << height << " -> " << output_width << "x"
              << output_height;
    if (exact) {
        std::cout << " (a medida: solo esa interna)";
    } else if (range.known()) {
        std::cout << " (interna admitida " << range.min_width << "x" << range.min_height << " - " << range.max_width
                  << "x" << range.max_height << ", optima " << range.optimal_width << "x" << range.optimal_height << ")";
    }
    std::cout << ", modelo transformer\n";
    return true;
}

bool DlssUpscaler::featureReady() const {
    impl_->wait();
    return impl_->feature != nullptr;
}

bool DlssUpscaler::fits(std::uint32_t render_width, std::uint32_t render_height) const {
    impl_->wait();
    const Impl& d = *impl_;
    if (d.feature == nullptr || render_width > d.max_width || render_height > d.max_height) return false;
    // A la medida de creacion NGX evalua siempre; por debajo, solo dentro del
    // rango del modo (sin rango, a la medida, nada mas).
    if (render_width == d.max_width && render_height == d.max_height) return true;
    return d.range.known() && d.range.contains(render_width, render_height);
}

UpscaleQuality DlssUpscaler::featureMode() const {
    impl_->wait();
    return impl_->mode;
}
const DlssRenderRange& DlssUpscaler::featureRange() const {
    impl_->wait();
    return impl_->range;
}
const std::string& DlssUpscaler::lastError() const {
    impl_->wait();
    return impl_->last_error;
}

void DlssUpscaler::Impl::releaseFeature() {
    if (feature != nullptr) NVSDK_NGX_VULKAN_ReleaseFeature(feature);
    feature = nullptr;
    max_width = max_height = 0;
    range = DlssRenderRange{};
}

void DlssUpscaler::releaseFeature() {
    // (Arrancando aun no hay ninguna: quien no usa DLSS no lo espera.)
    if (!impl_->starting.load(std::memory_order_acquire)) impl_->releaseFeature();
}

bool DlssUpscaler::evaluate(const UpscaleDispatch& in) {
    impl_->wait();
    Impl& d = *impl_;
    if (d.feature == nullptr) return false;
    // Fuera del rango de la feature NGX no evalua (ni escribe la salida).
    if (!fits(in.render_width, in.render_height)) {
        d.last_error = "resolucion interna " + std::to_string(in.render_width) + "x" + std::to_string(in.render_height) +
                       " fuera de la feature";
        return false;
    }
    const auto resource = [](const UpscaleImage& image, bool read_write) {
        VkImageSubresourceRange range{};
        range.aspectMask = image.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        range.levelCount = 1;
        range.layerCount = 1;
        return NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, range, image.format, image.width,
                                                       image.height, read_write);
    };
    NVSDK_NGX_Resource_VK color = resource(in.color, false);
    NVSDK_NGX_Resource_VK depth = resource(in.depth, false);
    NVSDK_NGX_Resource_VK motion = resource(in.motion, false);
    NVSDK_NGX_Resource_VK output = resource(in.output, true);
    NVSDK_NGX_VK_DLSS_Eval_Params eval{};
    eval.Feature.pInColor = &color;
    eval.Feature.pInOutput = &output;
    eval.pInDepth = &depth;
    eval.pInMotionVectors = &motion;
    // Mascara reactiva (RM-capas): la misma que recibe FSR 3 (opacidad de los
    // transparentes y peso de los reflejos nitidos, R8 a la resolucion
    // interna). En NGX es la "Bias Current Color Mask": 1 = fiarse del color
    // de este frame (sin estela en particulas, vidrio, agua y suelos pulidos).
    // pInTransparencyMask sigue reservada en el SDK 310.9: no se pasa.
    NVSDK_NGX_Resource_VK bias{};
    if (in.reactive.image != VK_NULL_HANDLE) {
        bias = resource(in.reactive, false);
        eval.pInBiasCurrentColorMask = &bias;
        eval.InBiasCurrentColorSubrectBase = NVSDK_NGX_Coordinates{0, 0};
    }
    const float sign = jitterSign();
    eval.InJitterOffsetX = in.jitter_x * sign;
    eval.InJitterOffsetY = in.jitter_y * sign;
    eval.InRenderSubrectDimensions = NVSDK_NGX_Dimensions{in.render_width, in.render_height};
    eval.InReset = in.reset ? 1 : 0;
    // Del pixel actual al del frame anterior, en pixeles internos.
    eval.InMVScaleX = -static_cast<float>(in.render_width);
    eval.InMVScaleY = -static_cast<float>(in.render_height);
    eval.InPreExposure = 1.0f;
    eval.InExposureScale = 1.0f;
    eval.InFrameTimeDeltaInMsec = in.frame_ms;
    const NVSDK_NGX_Result result = NGX_VULKAN_EVALUATE_DLSS_EXT(in.command_buffer, d.feature, d.parameters, &eval);
    if (NVSDK_NGX_FAILED(result)) {
        d.last_error = ngxError(result);
        // (Una vez por feature y luego cada 600: antes, una linea por frame.)
        if (d.failures++ % 600 == 0) {
            std::cerr << "[DLSS] Fallo al evaluar (" << d.last_error << ") con " << in.render_width << "x"
                      << in.render_height << " -> " << in.output.width << "x" << in.output.height << "\n";
        }
        return false;
    }
    d.failures = 0;
    return true;
}

// --- Ray Reconstruction ---

bool DlssUpscaler::rayReconstructionAvailable() const {
    impl_->wait();
    return impl_->rr_available;
}
const std::string& DlssUpscaler::rayReconstructionStatus() const {
    impl_->wait();
    return impl_->rr_status;
}

bool DlssUpscaler::rayReconstructionFits(std::uint32_t render_width, std::uint32_t render_height,
                                         std::uint32_t output_width, std::uint32_t output_height,
                                         UpscaleQuality mode) const {
    impl_->wait();
    const Impl& d = *impl_;
    return d.rr_feature != nullptr && d.rr_render_width == render_width && d.rr_render_height == render_height &&
           d.rr_output_width == output_width && d.rr_output_height == output_height && d.rr_mode == mode;
}

bool DlssUpscaler::createRayReconstruction(VkCommandBuffer command_buffer, std::uint32_t render_width,
                                           std::uint32_t render_height, std::uint32_t output_width,
                                           std::uint32_t output_height, UpscaleQuality mode, std::string& error) {
    impl_->wait();
    Impl& d = *impl_;
    releaseRayReconstruction();
    if (!d.rr_available) {
        error = d.rr_status;
        return false;
    }
    NVSDK_NGX_DLSSD_Create_Params create{};
    create.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
    create.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;  // en w de la normal
    create.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
    create.InWidth = render_width;
    create.InHeight = render_height;
    create.InTargetWidth = output_width;
    create.InTargetHeight = output_height;
    create.InPerfQualityValue = ngxMode(mode);
    // Sin AutoExposure: Ray Reconstruction no la tiene (la imagen ya va en la
    // escala de la escena, con el gris medio cerca de 0.18).
    create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    NVSDK_NGX_Parameter_SetI(d.rr_parameters, NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, 1);
    const NVSDK_NGX_Result result =
        NGX_VULKAN_CREATE_DLSSD_EXT1(d.device, command_buffer, 1, 1, &d.rr_feature, d.rr_parameters, &create);
    if (NVSDK_NGX_FAILED(result)) {
        d.rr_feature = nullptr;
        error = "no se pudo crear Ray Reconstruction (" + ngxError(result) + ")";
        return false;
    }
    d.rr_render_width = render_width;
    d.rr_render_height = render_height;
    d.rr_output_width = output_width;
    d.rr_output_height = output_height;
    d.rr_mode = mode;
    d.rr_failures = 0;
    d.last_error.clear();
    std::cout << "[DLSS] Ray Reconstruction " << modeName(mode) << " " << render_width << "x" << render_height << " -> "
              << output_width << "x" << output_height << "\n";
    return true;
}

void DlssUpscaler::Impl::releaseRayReconstruction() {
    if (rr_feature != nullptr) NVSDK_NGX_VULKAN_ReleaseFeature(rr_feature);
    rr_feature = nullptr;
    rr_render_width = rr_render_height = rr_output_width = rr_output_height = 0;
}

void DlssUpscaler::releaseRayReconstruction() {
    if (!impl_->starting.load(std::memory_order_acquire)) impl_->releaseRayReconstruction();
}

bool DlssUpscaler::evaluateRayReconstruction(const UpscaleDispatch& in) {
    impl_->wait();
    Impl& d = *impl_;
    if (d.rr_feature == nullptr) return false;
    if (in.render_width != d.rr_render_width || in.render_height != d.rr_render_height ||
        in.output.width != d.rr_output_width || in.output.height != d.rr_output_height) {
        d.last_error = "Ray Reconstruction creada con otra resolucion";
        return false;
    }
    NVSDK_NGX_Resource_VK color = ngxResource(in.color, false);
    NVSDK_NGX_Resource_VK output = ngxResource(in.output, true);
    NVSDK_NGX_Resource_VK depth = ngxResource(in.depth, false);
    NVSDK_NGX_Resource_VK motion = ngxResource(in.motion, false);
    NVSDK_NGX_Resource_VK diffuse = ngxResource(in.diffuse_albedo, false);
    NVSDK_NGX_Resource_VK specular = ngxResource(in.specular_albedo, false);
    NVSDK_NGX_Resource_VK normal = ngxResource(in.normal_roughness, false);
    NVSDK_NGX_VK_DLSSD_Eval_Params eval{};
    eval.pInColor = &color;
    eval.pInOutput = &output;
    eval.pInDepth = &depth;
    eval.pInMotionVectors = &motion;
    eval.pInDiffuseAlbedo = &diffuse;
    eval.pInSpecularAlbedo = &specular;
    eval.pInNormals = &normal;
    // (Empaquetada con la normal: InRoughnessMode_Packed.)
    eval.pInRoughness = &normal;
    NVSDK_NGX_Resource_VK bias{};
    if (in.reactive.image != VK_NULL_HANDLE) {
        bias = ngxResource(in.reactive, false);
        eval.pInBiasCurrentColorMask = &bias;
    }
    NVSDK_NGX_Resource_VK opaque{};
    if (in.before_transparency.image != VK_NULL_HANDLE) {
        opaque = ngxResource(in.before_transparency, false);
        eval.pInColorBeforeTransparency = &opaque;
    }
    // Los mismos signos que DLSS (evaluate).
    const float sign = jitterSign();
    eval.InJitterOffsetX = in.jitter_x * sign;
    eval.InJitterOffsetY = in.jitter_y * sign;
    eval.InRenderSubrectDimensions = NVSDK_NGX_Dimensions{in.render_width, in.render_height};
    eval.InReset = in.reset ? 1 : 0;
    eval.InMVScaleX = -static_cast<float>(in.render_width);
    eval.InMVScaleY = -static_cast<float>(in.render_height);
    eval.InPreExposure = 1.0f;
    eval.InExposureScale = 1.0f;
    eval.InFrameTimeDeltaInMsec = in.frame_ms;
    const NVSDK_NGX_Result result = NGX_VULKAN_EVALUATE_DLSSD_EXT(in.command_buffer, d.rr_feature, d.rr_parameters, &eval);
    if (NVSDK_NGX_FAILED(result)) {
        d.last_error = ngxError(result);
        if (d.rr_failures++ % 600 == 0) {
            std::cerr << "[DLSS] Fallo al evaluar Ray Reconstruction (" << d.last_error << ") con " << in.render_width
                      << "x" << in.render_height << " -> " << in.output.width << "x" << in.output.height << "\n";
        }
        return false;
    }
    d.rr_failures = 0;
    return true;
}

void DlssUpscaler::Impl::close() {
    releaseRayReconstruction();
    if (rr_parameters != nullptr) NVSDK_NGX_VULKAN_DestroyParameters(rr_parameters);
    rr_parameters = nullptr;
    rr_available = false;
    rr_status = "sin iniciar";
    releaseFeature();
    if (parameters != nullptr) NVSDK_NGX_VULKAN_DestroyParameters(parameters);
    parameters = nullptr;
    if (initialized) NVSDK_NGX_VULKAN_Shutdown1(device);
    initialized = false;
    available = false;
    device = VK_NULL_HANDLE;
}

void DlssUpscaler::shutdown() {
    impl_->wait();
    impl_->close();
}

#else  // sin DLSS

struct DlssUpscaler::Impl {};
DlssUpscaler::DlssUpscaler() : impl_(std::make_unique<Impl>()) {}
DlssUpscaler::~DlssUpscaler() = default;
bool DlssUpscaler::compiled() { return false; }
std::vector<std::string> DlssUpscaler::instanceExtensions() { return {}; }
std::vector<std::string> DlssUpscaler::deviceExtensions(VkInstance) { return {}; }
bool DlssUpscaler::initialize(VkInstance, VkPhysicalDevice, VkDevice, const std::filesystem::path&, std::string& error) {
    error = "el motor se compilo sin DLSS";
    return false;
}
void DlssUpscaler::start(VkInstance, VkPhysicalDevice, VkDevice, const std::filesystem::path&) {}
bool DlssUpscaler::starting() const { return false; }
bool DlssUpscaler::available() const { return false; }
bool DlssUpscaler::renderRange(UpscaleQuality, float, std::uint32_t, std::uint32_t, DlssRenderRange& range) const {
    range = DlssRenderRange{};
    return false;
}
bool DlssUpscaler::chooseMode(UpscaleQuality quality, float ratio, std::uint32_t, std::uint32_t, std::uint32_t,
                              std::uint32_t, UpscaleQuality& mode) const {
    mode = modeFor(quality, ratio);
    return false;
}
bool DlssUpscaler::createFeature(VkCommandBuffer, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, UpscaleQuality,
                                 float, bool, std::string& error) {
    error = "el motor se compilo sin DLSS";
    return false;
}
bool DlssUpscaler::featureReady() const { return false; }
bool DlssUpscaler::fits(std::uint32_t, std::uint32_t) const { return false; }
UpscaleQuality DlssUpscaler::featureMode() const { return UpscaleQuality::Native; }
const DlssRenderRange& DlssUpscaler::featureRange() const {
    static const DlssRenderRange empty{};
    return empty;
}
void DlssUpscaler::releaseFeature() {}
bool DlssUpscaler::evaluate(const UpscaleDispatch&) { return false; }
bool DlssUpscaler::rayReconstructionAvailable() const { return false; }
const std::string& DlssUpscaler::rayReconstructionStatus() const {
    static const std::string status = "este motor se compilo sin DLSS";
    return status;
}
bool DlssUpscaler::rayReconstructionFits(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, UpscaleQuality) const {
    return false;
}
bool DlssUpscaler::createRayReconstruction(VkCommandBuffer, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                                           UpscaleQuality, std::string& error) {
    error = rayReconstructionStatus();
    return false;
}
void DlssUpscaler::releaseRayReconstruction() {}
bool DlssUpscaler::evaluateRayReconstruction(const UpscaleDispatch&) { return false; }
const std::string& DlssUpscaler::lastError() const {
    static const std::string empty;
    return empty;
}
void DlssUpscaler::shutdown() {}

#endif

}  // namespace cramion::gfx
