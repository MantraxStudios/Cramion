#ifndef CRAMION_VK_TEMPORAL_UPSCALERS_H
#define CRAMION_VK_TEMPORAL_UPSCALERS_H

// Escaladores temporales de los fabricantes, sobre las mismas entradas que el
// TAA del motor (color HDR, profundidad y vectores de movimiento a la
// resolucion interna, y el jitter de la camara):
//
//   Fsr3Upscaler   AMD FidelityFX Super Resolution 3.1 (cualquier GPU). La
//                  DLL firmada (amd_fidelityfx_vk.dll) se carga al crearlo:
//                  sin ella, no esta disponible y el motor usa el TAA.
//   DlssUpscaler   NVIDIA DLSS 4 Super Resolution / DLAA (RTX): el modelo
//                  transformer. NGX pide extensiones de Vulkan que se anaden
//                  al crear la instancia y el dispositivo; nvngx_dlss.dll va
//                  junto al .exe. Y Ray Reconstruction (nvngx_dlssd.dll): la
//                  misma red, que ademas quita el ruido del path tracing en
//                  tiempo real; sustituye a Super Resolution mientras se usa.
//
// Las cabeceras de los SDK no salen de TemporalUpscalers.cpp.

#include "CramionFX/vk/GraphicsSettings.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cramion::gfx {

struct UpscaleImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool depth = false;
};

// Una llamada: las imagenes ya en su layout (entradas en
// SHADER_READ_ONLY_OPTIMAL, salida en GENERAL) y lo que pide cada SDK.
struct UpscaleDispatch {
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    UpscaleImage color;   // HDR lineal, resolucion interna
    UpscaleImage depth;   // [0 cerca, 1 lejos]
    UpscaleImage motion;  // UV actual - UV anterior (sin jitter), resolucion interna
    UpscaleImage output;  // pantalla (con uso STORAGE)
    // Opcional (image nula = sin ella): opacidad de los transparentes, R8 a la
    // resolucion interna. FSR 3 la usa como reactive y transparencyAndComposition;
    // DLSS, como Bias Current Color Mask (VulkanRenderer::setDlssReactiveMask).
    UpscaleImage reactive;
    std::uint32_t render_width = 0;
    std::uint32_t render_height = 0;
    float jitter_x = 0.0f;  // desplazamiento de la imagen este frame, en pixeles internos (+x derecha, +y abajo)
    float jitter_y = 0.0f;
    bool reset = false;     // la camara salto (corte, escena nueva): sin historia
    float frame_ms = 16.6f;
    float near_plane = 0.1f;
    float far_plane = 1000.0f;
    float fov_y = 1.2f;     // radianes
    // Solo Ray Reconstruction (evaluateRayReconstruction): lo que refleja el
    // material de cada pixel, sin ruido (rt_rr_guides.comp), a la resolucion
    // interna.
    UpscaleImage diffuse_albedo;    // lineal
    UpscaleImage specular_albedo;   // reflectancia media hacia la camara
    UpscaleImage normal_roughness;  // xyz = normal de mundo, w = rugosidad lineal
    // Opcional: el color antes de lo transparente (contra las estelas de las
    // particulas), del mismo formato que `color`.
    UpscaleImage before_transparency;
};

class Fsr3Upscaler {
public:
    Fsr3Upscaler();
    ~Fsr3Upscaler();
    Fsr3Upscaler(const Fsr3Upscaler&) = delete;
    Fsr3Upscaler& operator=(const Fsr3Upscaler&) = delete;

    // El motor se compilo con FSR 3 y la DLL esta junto al ejecutable.
    static bool supported();
    bool create(VkInstance instance, VkDevice device, VkPhysicalDevice physical_device, std::uint32_t max_render_width,
                std::uint32_t max_render_height, std::uint32_t output_width, std::uint32_t output_height,
                std::string& error);
    void destroy();
    bool ready() const;
    bool dispatch(const UpscaleDispatch& d);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Resoluciones internas que NGX admite con un modo y una salida
// (NGX_DLSS_GET_OPTIMAL_SETTINGS): la optima del modo y el rango de la
// resolucion dinamica. Un subrectangulo menor que la feature tiene que caer
// dentro: fuera, NGX no evalua (0xBAD00005, parametro no valido) y no escribe
// la salida (la imagen salia negra). DLAA casi no tiene rango (99-100 %). A la
// medida exacta de creacion evalua siempre, este o no en el rango.
struct DlssRenderRange {
    std::uint32_t optimal_width = 0;
    std::uint32_t optimal_height = 0;
    std::uint32_t min_width = 0;
    std::uint32_t min_height = 0;
    std::uint32_t max_width = 0;
    std::uint32_t max_height = 0;
    bool known() const { return max_width > 0 && max_height > 0; }
    bool contains(std::uint32_t width, std::uint32_t height) const {
        return width >= min_width && height >= min_height && width <= max_width && height <= max_height;
    }
};

class DlssUpscaler {
public:
    DlssUpscaler();
    ~DlssUpscaler();
    DlssUpscaler(const DlssUpscaler&) = delete;
    DlssUpscaler& operator=(const DlssUpscaler&) = delete;

    static bool compiled();
    // Lo que NGX necesita en la instancia y en el dispositivo (se anaden si existen).
    static std::vector<std::string> instanceExtensions();
    static std::vector<std::string> deviceExtensions(VkInstance instance);
    // El modo de NGX de una calidad (Native = DLAA). Con Custom, el de la
    // proporcion interna / salida `ratio`. Nunca devuelve Custom.
    static UpscaleQuality modeFor(UpscaleQuality quality, float ratio);
    static const char* modeName(UpscaleQuality mode);

    // Tras crear el dispositivo. false si la GPU o el controlador no tienen DLSS.
    bool initialize(VkInstance instance, VkPhysicalDevice physical_device, VkDevice device,
                    const std::filesystem::path& logs_folder, std::string& error);
    // Lo mismo en otro hilo: cargar y comprobar las DLL de NGX (mas de 100 MB)
    // tarda mas de un segundo y el renderizador tiene otras cosas que crear. El
    // motivo, si falla, va al log. Lo que pregunte o use DLSS espera a que
    // termine; lo que solo suelta la feature, no (aun no hay).
    void start(VkInstance instance, VkPhysicalDevice physical_device, VkDevice device,
               const std::filesystem::path& logs_folder);
    // start() aun no termino (preguntarlo no espera).
    bool starting() const;
    bool available() const;
    // Lo que NGX admite con el modo de esa calidad (modeFor) y esa salida.
    // false (y el rango vacio) si no lo sabe.
    bool renderRange(UpscaleQuality quality, float ratio, std::uint32_t output_width, std::uint32_t output_height,
                     DlssRenderRange& range) const;
    // El modo con el que una interna va como subrectangulo de una feature
    // creada a la maxima: el de la calidad (modeFor) si su rango la admite;
    // si no (el presupuesto adaptativo la bajo: DLAA no tiene rango y cada
    // modo tiene un minimo), el que la admita con la optima mas cerca. false
    // (y `mode` el de la calidad) si ninguno la admite o NGX no da rangos:
    // entonces la feature se crea a la medida (exact).
    bool chooseMode(UpscaleQuality quality, float ratio, std::uint32_t output_width, std::uint32_t output_height,
                    std::uint32_t render_width, std::uint32_t render_height, UpscaleQuality& mode) const;
    // Resolucion interna maxima (la de las imagenes; cada frame puede ir un
    // subrectangulo menor dentro del rango del modo) y de salida, y el modo
    // (modeFor(quality, ratio)). `exact`: la feature va justo a esa interna,
    // sin ajustarla al rango del modo y sin subrectangulos (NGX evalua
    // siempre a la medida de creacion: UltraRendimiento da 640x354 - 640x354
    // a 1920x1061 y evalua 634x350 y 768x424 creado a esa medida).
    bool createFeature(VkCommandBuffer command_buffer, std::uint32_t render_width, std::uint32_t render_height,
                       std::uint32_t output_width, std::uint32_t output_height, UpscaleQuality quality, float ratio,
                       bool exact, std::string& error);
    bool featureReady() const;
    // La resolucion interna de este frame cabe en la feature creada: es la
    // de creacion, o una menor dentro del rango de su modo.
    bool fits(std::uint32_t render_width, std::uint32_t render_height) const;
    UpscaleQuality featureMode() const;
    const DlssRenderRange& featureRange() const;
    void releaseFeature();

    // --- Ray Reconstruction (path tracing en tiempo real) ---
    // La GPU, el controlador y nvngx_dlssd.dll lo tienen. Si no, el motivo en
    // rayReconstructionStatus().
    bool rayReconstructionAvailable() const;
    // Sin esperar a start(): mientras arranca, se da por hecho que si.
    bool rayReconstructionExpected() const { return starting() || rayReconstructionAvailable(); }
    const std::string& rayReconstructionStatus() const;
    // Va siempre a la medida exacta (no admite resolucion dinamica: guia de
    // integracion 3.3): con otra interna, otra salida u otro modo se rehace.
    bool createRayReconstruction(VkCommandBuffer command_buffer, std::uint32_t render_width, std::uint32_t render_height,
                                 std::uint32_t output_width, std::uint32_t output_height, UpscaleQuality mode,
                                 std::string& error);
    bool rayReconstructionFits(std::uint32_t render_width, std::uint32_t render_height, std::uint32_t output_width,
                               std::uint32_t output_height, UpscaleQuality mode) const;
    void releaseRayReconstruction();
    bool evaluateRayReconstruction(const UpscaleDispatch& d);
    bool evaluate(const UpscaleDispatch& d);
    // El codigo de NGX del ultimo evaluate que fallo ("0xBAD00005").
    const std::string& lastError() const;
    // Antes de destruir el dispositivo.
    void shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_TEMPORAL_UPSCALERS_H
