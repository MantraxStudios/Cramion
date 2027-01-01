#ifndef CRAMION_VK_VULKAN_DEVICE_H
#define CRAMION_VK_VULKAN_DEVICE_H

#include "CramionFX/vk/DisplayOutput.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Vulkan Memory Allocator (vendor/vma): tipo opaco, la cabecera solo la ven
// los .cpp de CramionFX.
struct VmaAllocator_T;
struct VmaPool_T;

namespace cramion::gfx {

class VulkanInstance;
class VulkanSurface;
class StagingRing;
class VulkanDevice;  // (GpuTicket la apunta; el friend solo no la declara fuera de MSVC)

// Trabajo enviado a la GPU sin esperarlo (VulkanDevice::submitAsync). Se
// consulta su fence sin bloquear: el hilo principal adopta el resultado
// cuando done() da true. El command buffer y lo que haya que mantener vivo
// (staging) los suelta VulkanDevice::collectAsync cuando la GPU termina.
class GpuTicket {
public:
    // true cuando la GPU termino. No bloquea. Desde cualquier hilo.
    bool done() const;
    // Bloquea hasta que termine. Solo para los caminos sincronos de reserva
    // (CVars de streaming apagadas), nunca en el camino normal del frame.
    void wait() const;

private:
    friend class VulkanDevice;
    const vk::raii::Device* device_ = nullptr;
    const VulkanDevice* owner_ = nullptr;  // espera con tope e informe (waitFence)
    vk::raii::Fence fence_{nullptr};
    mutable std::atomic<bool> signaled_{false};
};

// Quien ejecuta las tareas en segundo plano de CramionFX (decodificar las
// texturas de las capas, la malla del terreno para los rayos, la vegetacion).
// CramionCore le pasa su sistema de jobs; sin el, un hilo propio.
using TaskScheduler = std::function<void(std::function<void()>)>;

// Paso 3 de la inicializacion: eleccion del dispositivo fisico y creacion del
// dispositivo logico con sus colas.
//
// Requisitos que debe cumplir una GPU para ser aceptada:
//   - Vulkan (cualquier version) con VK_KHR_swapchain.
//   - Una familia de colas con graficos y otra capaz de presentar en la
//     superficie (pueden ser la misma).
//   - Al menos un formato y un modo de presentacion en la superficie.
// Con Vulkan 1.3, dynamic rendering, synchronization2 y limites de escritorio
// va por el camino completo; si no (moviles, GPU antiguas), por el modo
// compatible (VulkanCompat.h): mismas imagenes con menos recursos por shader.
class VulkanDevice {
public:
    VulkanDevice() = default;
    ~VulkanDevice();

    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

    // `required`: la GPU que pide OpenXR (la del casco); `extra_extensions`:
    // las extensiones de dispositivo que pide. `optional_extensions`: se
    // activan si la GPU las tiene, sin avisar (compartir memoria con un
    // runtime de VR: el casco se puede conectar despues).
    void initialize(const VulkanInstance& instance, const VulkanSurface& surface, VkPhysicalDevice required = VK_NULL_HANDLE,
                    const std::vector<std::string>& extra_extensions = {},
                    const std::vector<std::string>& optional_extensions = {});
    void shutdown();

    const std::vector<std::string>& enabledExtensions() const { return enabled_extensions_; }
    bool extensionAvailable(const std::string& name) const;  // la GPU la tiene (activada o no)

    const vk::raii::PhysicalDevice& physicalDevice() const { return physical_device_; }
    const vk::raii::Device& handle() const { return device_; }
    const vk::raii::Queue& graphicsQueue() const { return graphics_queue_; }
    // Diagnostico de cuelgues de la GPU (CRAMION_GPU_CHECKPOINTS=1 en NVIDIA:
    // VK_NV_device_diagnostic_checkpoints). markPass deja una marca por pase y,
    // si se pierde el dispositivo, reportDeviceLost dice en cual iba la GPU.
    bool checkpointsEnabled() const { return checkpoints_enabled_; }
    // VK_EXT_device_fault (si la GPU lo tiene, siempre activo: no cuesta nada
    // por frame): tras un ErrorDeviceLost el driver dice que fallo (fallo de
    // pagina, instruccion no valida, tiempo agotado...) y en que direccion.
    bool deviceFaultEnabled() const { return device_fault_enabled_; }
    // Etiquetas de VK_EXT_debug_utils en los command buffers (markPass, para
    // RenderDoc, Nsight y los mensajes de la validacion). Solo si la instancia
    // trae la extension: con la validacion o con CRAMION_VK_DEBUG_NAMES=1.
    bool debugLabelsEnabled() const { return debug_labels_enabled_; }
    // Extensiones de salida activadas (DisplayOutput.h): present_id,
    // present_wait, NVIDIA Reflex, AMD Anti-Lag 2 y metadatos HDR. Todas
    // opcionales; CRAMION_OUTPUT_EXTENSIONS=0 no activa ninguna.
    const OutputExtensions& outputExtensions() const { return output_extensions_; }
    // NVIDIA Reflex: la cola de transferencia (subidas del streaming) es
    // trabajo fuera de banda, que no cuente en la latencia del frame
    // (vkQueueNotifyOutOfBandNV). Sin Reflex o sin esa cola no hace nada.
    // true si se aviso.
    bool notifyTransferQueueOutOfBand() const;
    // Nombre de un objeto de Vulkan (buffer, imagen, pipeline, command
    // buffer...) para RenderDoc, Nsight y los mensajes de la validacion
    // (vkSetDebugUtilsObjectNameEXT). No hace nada sin VK_EXT_debug_utils (sin
    // la validacion ni CRAMION_VK_DEBUG_NAMES), con el handle nulo o sin nombre. El texto se copia:
    // vale un temporal. Desde cualquier hilo (el objeto no debe usarse a la
    // vez en otro, como pide Vulkan). La plantilla toma el handle de
    // vulkan-hpp sin raii (`*buffer_`, `cmd`...).
    void setObjectName(vk::ObjectType type, std::uint64_t handle, const char* name) const;
    template <class Handle>
    void setObjectName(Handle handle, const char* name) const {
        if (!debug_labels_enabled_) return;
        // (Conversion al estilo de los VK_DEFINE_HANDLE: puntero o uint64_t.)
        const auto raw = static_cast<typename Handle::CType>(handle);
        setObjectName(Handle::objectType, (std::uint64_t)(raw), name);
    }
    // ErrorDeviceLost (o una espera que agoto su tope): junta las ultimas
    // marcas, lo que diga VK_EXT_device_fault y `detail`, lo imprime y lo
    // guarda en %LOCALAPPDATA%/Cramion/Crashes/DeviceLost-<fecha>.txt. Una
    // sola vez por proceso (despues falla todo a la vez); desde cualquier hilo.
    void reportDeviceLost(const char* where, const std::string& detail = {}) const;

    // --- Aviso de dispositivo perdido (para el autoguardado del editor) ---
    struct DeviceLostReport {
        std::string where;           // "drawFrame", "waitIdle", "espera de fence"...
        std::string text;            // informe completo (lo que se escribio)
        std::filesystem::path file;  // vacio si no se pudo escribir
    };
    using DeviceLostHandler = std::function<void(const DeviceLostReport&)>;
    // Lo llama VulkanRenderer::drawFrame UNA vez, en el hilo principal, antes
    // de relanzar el vk::DeviceLostError (el editor guarda ahi la escena). El
    // informe ya esta escrito. Registrar antes del bucle principal.
    static void setDeviceLostHandler(DeviceLostHandler handler);
    // Llama al de arriba (una vez) si ya hubo un informe. Hilo principal.
    static void notifyDeviceLost();
    // ¿Se perdio el dispositivo en este proceso? (cualquier hilo). El informe,
    // vacio si no.
    static bool deviceLostOccurred();
    static DeviceLostReport deviceLostReport();

    // Espera a una fence con tope (CRAMION_GPU_TIMEOUT_MS, 10000 por defecto;
    // 0 = sin tope): pasado el tope se trata como dispositivo perdido
    // (reportDeviceLost con `where`) y lanza vk::DeviceLostError en vez de
    // colgar el programa para siempre. A los 2 s avisa una vez en el log.
    void waitFence(vk::Fence fence, const char* where) const;
    static std::uint64_t gpuTimeoutNanoseconds();
    const vk::raii::Queue& presentQueue() const { return present_queue_; }
    const QueueFamilyIndices& queueFamilies() const { return queue_families_; }
    // La cola se usa desde varios hilos (las subidas del streaming): todo lo
    // que la toque (submit, present, waitIdle, OpenXR, ImGui) con esto puesto.
    std::mutex& queueMutex() const { return queue_mutex_; }

    const std::string& name() const { return device_name_; }
    std::uint32_t apiVersion() const { return api_version_; }

    // Espera a que la GPU termine todo el trabajo pendiente.
    void waitIdle() const;

    // --- Memoria (VMA) ---
    // Asignador comun de buffers y texturas: reparte bloques grandes entre los
    // recursos en lugar de una vkAllocateMemory por recurso (lenta y con el
    // limite maxMemoryAllocationCount, 4096 en muchos drivers).
    VmaAllocator_T* allocator() const { return allocator_; }
    // Prioridad de cada reserva (VK_EXT_memory_priority): si no cabe todo en la
    // VRAM, el sistema saca a la memoria del PC un poco de todo y no lo ultimo
    // que se creo. Destinos de render, mapas de sombras y lo que escribe la GPU
    // en cada frame, 1; la escena de rayos, 0.8. Las mallas y las texturas, 0.4:
    // algo por debajo de lo que reservan DLSS y FSR por su cuenta (0.5, sin
    // ajuste), que fuera de la VRAM pasan de 1 a 11 ms. De ellas siempre hay
    // muchas que no se ven, y el streaming las vuelve a bajar solo.
    bool memoryPrioritySupported() const { return memory_priority_supported_; }
    // VK_EXT_conditional_rendering: lo grabado se hace o no segun un buffer que
    // escribe la propia GPU en ese cuadro (WaterSight.h).
    // Contar triangulos y pixeles por trozos de pasada (GpuProfiler::countBegin).
    bool statisticsSupported() const { return statistics_supported_; }
    bool conditionalRenderingSupported() const { return conditional_rendering_supported_; }
    // Va en VmaAllocationCreateInfo::priority de TODAS las reservas de VMA. Sin
    // ella vale 0, y con la VRAM llena VMA ya no abre bloques nuevos: reserva
    // suelto cada recurso con esa prioridad, que es lo primero en salir.
    static constexpr float kMemoryPriority = 0.4f;
    // Almacenes de la escena de rayos, aparte de los bloques comunes. Scene: lo
    // que leen los rayos, por delante de mallas y texturas (un rayo salta sin
    // parar por esos buffers: fuera de la VRAM la luz rebotada costaba veinte
    // veces mas). Passing: lo que solo vive unos frames (las BLAS antes de
    // compactarlas), que en los bloques de los demas dejaba cientos de MB de
    // huecos sin devolver. Nulos sin rayos: se usan los bloques comunes.
    enum class RayMemory : std::uint8_t { Scene, Passing };
    VmaPool_T* rayMemory(RayMemory kind) const { return ray_pools_[static_cast<std::size_t>(kind)]; }
    std::uint32_t rayMemoryType() const { return ray_memory_type_; }
    static constexpr float kRayMemoryPriority = 0.8f;
    // Lo que pesa 1 MB o mas (mallas, texturas) lleva su propia memoria: al
    // soltarse se devuelve entera. En los bloques comunes, lo pequeno que
    // quedaba entre lo grande retenia mas de la mitad de cada bloque vacia
    // (600 MB en un mapa grande con streaming). Si las reservas llegan a la
    // mitad de las que admite el driver, vuelve a los bloques.
    static constexpr vk::DeviceSize kOwnMemoryBytes = 1ull << 20;
    bool ownMemory(vk::DeviceSize size) const;
    // Anillo de staging persistente (mapeado) de las subidas (UploadBatch).
    // Nulo antes de initialize y despues de shutdown.
    StagingRing* stagingRing() const { return staging_ring_.get(); }

    // --- Cola de transferencia ---
    // Familia de colas solo de copias (sin graficos), si la GPU la tiene y no
    // se esta en modo compatible. Las subidas de UploadBatch copian alli y
    // pasan la propiedad de los recursos a la cola de graficos.
    // CRAMION_VK_NO_TRANSFER_QUEUE=1 la desactiva (pruebas).
    bool hasTransferQueue() const { return transfer_family_ != UINT32_MAX; }
    std::uint32_t transferFamily() const { return transfer_family_; }
    std::uint32_t graphicsFamily() const { return queue_families_.graphics; }

    // Envia un lote de subida sin esperar (UploadBatch::submit). `transfer`:
    // las copias en la cola de transferencia (puede ser nulo); `graphics`: lo
    // de la cola de graficos (recibir la propiedad, mips...), que espera a las
    // copias con un semaforo. Si solo hay `graphics`, va todo ahi. El ticket
    // es la fence del ultimo envio; `keep_alive` vive hasta que la GPU termina
    // (lo suelta collectAsync).
    std::shared_ptr<GpuTicket> submitUpload(vk::CommandBuffer transfer, vk::CommandBuffer graphics,
                                            std::shared_ptr<const void> keep_alive) const;

    // Mensajes de detalle (cada modelo subido, cada textura...): solo con
    // CRAMION_LOG_LEVEL=debug (o CRAMION_VK_VERBOSE=1). std::cout sincroniza
    // con stdio y desde los hilos de subida eran cientos de lineas por minuto.
    static bool debugLog();

    // Indice del primer tipo de memoria compatible con `type_bits` que tenga
    // las propiedades pedidas. Lanza si la GPU no ofrece ninguno.
    std::uint32_t findMemoryType(std::uint32_t type_bits,
                                 vk::MemoryPropertyFlags properties) const;

    // Graba y ejecuta un command buffer de usar y tirar, y espera a que
    // termine. Para copias de staging y transiciones puntuales de layout.
    // Se puede llamar desde cualquier hilo.
    void submitOneTime(const std::function<void(const vk::raii::CommandBuffer&)>& record) const;

    // Como submitOneTime pero SIN esperar: graba, envia (cola de graficos,
    // con queueMutex) y devuelve un ticket con su fence. `keep_alive` (el
    // staging, las imagenes de destino...) vive hasta que la GPU termina.
    // Desde cualquier hilo. Nunca bloquea en la GPU.
    std::shared_ptr<GpuTicket> submitAsync(const std::function<void(const vk::raii::CommandBuffer&)>& record,
                                           std::vector<std::shared_ptr<const void>> keep_alive = {}) const;
    // Hilo principal, una vez por frame: suelta los command buffers y lo
    // mantenido vivo de los envios que ya terminaron. Devuelve los que siguen
    // en vuelo.
    std::size_t collectAsync() const;
    std::size_t asyncInFlight() const;
    // Cola de retirada por fence: `resources` (buffers, imagenes, pipelines
    // viejos que aun puede usar algun frame en vuelo) viven hasta que la GPU
    // termina TODO lo enviado hasta ahora a la cola de graficos (un envio
    // vacio con fence: su senal cubre lo anterior en la cola). Los suelta
    // collectAsync. En lugar de waitIdle al reemplazar un recurso. Lo usado
    // en la cola de transferencia no cuenta (no pasa por aqui).
    void retireAfterGpu(std::vector<std::shared_ptr<const void>> resources) const;
    template <class T>
    static std::shared_ptr<const void> keepAlive(T&& resource) {
        return std::make_shared<std::decay_t<T>>(std::forward<T>(resource));
    }

    // Tareas en segundo plano (ver TaskScheduler). setTaskScheduler al
    // arrancar (nullptr = el hilo propio). runTask desde cualquier hilo;
    // drainTasks espera a que terminen todas (al destruir pasadas).
    void setTaskScheduler(TaskScheduler scheduler);
    void runTask(std::function<void()> task) const;
    void drainTasks() const;
    std::uint32_t tasksInFlight() const { return static_cast<std::uint32_t>(tasks_in_flight_.load()); }
    // Tareas largas de streaming (subir un modelo entero: decodificar sus
    // texturas y grabar sus copias). Van a un grupo pequeno de hilos propio
    // (CRAMION_STREAM_THREADS, 3 por defecto), no al planificador de las
    // tareas cortas: un modelo de varios segundos no deja sin hilos al
    // terreno ni a la vegetacion. Antes, un std::async (un hilo del sistema
    // creado y destruido) por modelo. drainTasks tambien las espera.
    void runStreamingTask(std::function<void()> task) const;
    // Cuantos hilos de streaming trabajan a la vez (0 = los de siempre,
    // CRAMION_STREAM_THREADS o 3). Una pantalla de carga pide mas (no corre
    // nada mas) y al acabar vuelve a 0: los que sobran terminan lo suyo y
    // se quedan esperando. Cualquier hilo.
    void setStreamingThreads(int count) const;

    // Formato de profundidad soportado por la GPU, elegido al inicializar.
    vk::Format depthFormat() const { return depth_format_; }

    // ¿Se activo depthClamp? La pasada de sombras lo usa para no perder los
    // objetos que quedan por delante del plano cercano de una cascada.
    bool depthClampSupported() const { return depth_clamp_supported_; }
    // Un tope al sesgo de profundidad por pendiente (vkCmdSetDepthBias).
    bool depthBiasClampSupported() const { return depth_bias_clamp_supported_; }
    // Una mezcla distinta en cada imagen de un mismo pase.
    bool independentBlendSupported() const { return independent_blend_supported_; }
    // vkCmdDrawIndexedIndirectCount y varios comandos por llamada (no en
    // muchas GPU de movil).
    bool indirectCountSupported() const { return indirect_count_supported_; }
    // firstInstance en los comandos de dibujo indirecto (vegetacion, hierba):
    // obligatorio en el camino completo; algunos moviles no lo tienen.
    bool drawIndirectFirstInstanceSupported() const { return draw_indirect_first_instance_; }
    bool textureCompressionBcSupported() const { return texture_compression_bc_supported_; }
    // Poligonos como lineas (vista Wireframe).
    bool fillModeNonSolidSupported() const { return fill_mode_non_solid_supported_; }
    // Shaders de teselacion (materiales con relieve teselado).
    bool tessellationSupported() const { return tessellation_supported_; }
    // Modo compatible (VulkanCompat.h): moviles y GPU sin lo del camino de
    // escritorio. Shaders de shaders/compat, recursos por shader dentro de
    // los minimos de Vulkan, G-buffer de 4 destinos, culling en la CPU.
    bool compatMode() const { return compat_mode_; }
    const std::string& compatReason() const { return compat_reason_; }
    const vk::PhysicalDeviceLimits& limits() const { return limits_; }
    // Texturas comprimidas de movil (para elegir el formato de las texturas).
    bool textureCompressionAstcSupported() const { return texture_compression_astc_supported_; }
    bool textureCompressionEtc2Supported() const { return texture_compression_etc2_supported_; }

    // Trazado de rayos por hardware (ray queries + estructuras de
    // aceleracion, con direcciones de buffer y texturas indexadas en los
    // shaders). Opcional: sin el, la GI y los reflejos son de pantalla.
    bool rayTracingSupported() const { return ray_tracing_supported_; }
    // Opcionales de las GPUs actuales (RTX 40/50, RDNA 3+...).
    bool opacityMicromapSupported() const { return opacity_micromap_supported_; }
    bool rayTracingPipelineSupported() const { return ray_tracing_pipeline_supported_; }
    bool invocationReorderSupported() const { return invocation_reorder_supported_; }
    bool meshShaderSupported() const { return mesh_shader_supported_; }

    // Memoria de video real (VK_EXT_memory_budget): lo que usa este proceso
    // y lo que el sistema le deja usar ahora mismo (baja si otras apps, como
    // el editor abierto a la vez, ocupan la GPU). false si el driver no lo
    // informa.
    bool videoMemory(std::uint64_t& used_bytes, std::uint64_t& budget_bytes) const;
    // Memoria de video ya reservada pero vacia: los huecos dentro de los bloques del
    // asignador (VMA) que dejo lo que se fue. Cuenta como usada en videoMemory, y lo
    // siguiente que se suba cabe ahi.
    std::uint64_t reusableVideoMemory() const;

    // Cache de pipelines en disco: el primer arranque compila los shaders para
    // esta GPU y los siguientes los leen ya compilados. Todos los pipelines se
    // crean con pipelineCache(), que ademas los cuenta (progreso de la carga).
    // La carga va en otro hilo (pasa de 100 MB): pipelineCache la espera.
    void loadPipelineCache(const std::filesystem::path& file);
    // Empieza a leer ese archivo en otro hilo, para loadPipelineCache (vale
    // antes de crear el dispositivo).
    void readPipelineCacheAhead(const std::filesystem::path& file);
    // (Sin pipelines nuevos desde la ultima vez, no escribe nada.) En cualquier hilo.
    void savePipelineCache() const;
    const vk::raii::PipelineCache& pipelineCache() const;
    // Memoria baja (Android, aviso critico): guarda la cache en disco y la
    // cambia por una vacia (el driver suelta lo que guardaba). Con tareas en
    // segundo plano en marcha no hace nada (sin esperarlas). Al guardar
    // despues se junta con la del disco (no se pierde lo de antes). Hilo
    // principal (el de los pipelines). Devuelve los bytes que tenia (0 si nada).
    std::uint64_t trimPipelineCache();
    std::uint32_t pipelinesCreated() const { return pipelines_created_; }
    // Se llama en el hilo que la pone: con cada pipeline que crea y mientras espera a los
    // que crean otros (PipelineBatch, reportPipelines).
    void setPipelineCallback(std::function<void(std::uint32_t)> callback);
    void reportPipelines() const;

private:
    void pickPhysicalDevice(const VulkanInstance& instance, const VulkanSurface& surface, VkPhysicalDevice required);
    void createLogicalDevice();

    // Devuelve 0 si la GPU no sirve; cuanto mayor la puntuacion, mejor.
    static std::uint32_t rateDevice(const vk::raii::PhysicalDevice& candidate,
                                    const vk::raii::SurfaceKHR& surface);
    static QueueFamilyIndices findQueueFamilies(const vk::raii::PhysicalDevice& candidate,
                                                const vk::raii::SurfaceKHR& surface);
    static bool supportsRequiredExtensions(const vk::raii::PhysicalDevice& candidate);
    static bool supportsRayTracing(const vk::raii::PhysicalDevice& candidate);
    // Modo compatible: dispositivo con las extensiones y caracteristicas que
    // tenga (Vulkan 1.0-1.2, moviles), sin trazado de rayos ni mesh shaders.
    void createCompatLogicalDevice(const char* reason);
    // Familia de colas solo de transferencia (UINT32_MAX si no hay o no sirve).
    static std::uint32_t findTransferFamily(const vk::raii::PhysicalDevice& candidate, std::uint32_t graphics,
                                            std::uint32_t present);
    // VMA y el anillo de staging, con el dispositivo ya creado.
    void createAllocator(const VulkanInstance& instance);
    void destroyAllocator();

    // Primer formato de profundidad de la lista de preferencias que la GPU
    // admita como attachment.
    void selectDepthFormat();

    vk::raii::PhysicalDevice physical_device_{nullptr};
    vk::raii::Device device_{nullptr};
    vk::raii::Queue graphics_queue_{nullptr};
    vk::raii::Queue present_queue_{nullptr};
    vk::raii::Queue transfer_queue_{nullptr};  // cola de transferencia dedicada (si hay)
    std::uint32_t transfer_family_ = UINT32_MAX;
    mutable std::mutex transfer_queue_mutex_;

    void createRayPools();
    VmaAllocator_T* allocator_ = nullptr;
    VmaPool_T* ray_pools_[2] = {nullptr, nullptr};  // RayMemory
    std::uint32_t ray_memory_type_ = 0;
    std::shared_ptr<StagingRing> staging_ring_;  // (shared_ptr: tipo incompleto aqui)

    // Pool aparte para los comandos de usar y tirar (copias de staging).
    vk::raii::CommandPool transient_pool_{nullptr};
    mutable std::mutex transient_mutex_;
    mutable std::mutex queue_mutex_;

    QueueFamilyIndices queue_families_{};
    vk::Format depth_format_ = vk::Format::eUndefined;
    bool depth_clamp_supported_ = false;
    bool depth_bias_clamp_supported_ = false;
    bool independent_blend_supported_ = true;
    bool indirect_count_supported_ = true;
    bool draw_indirect_first_instance_ = true;
    bool texture_compression_bc_supported_ = false;
    bool fill_mode_non_solid_supported_ = false;
    bool tessellation_supported_ = false;
    bool ray_tracing_supported_ = false;
    bool opacity_micromap_supported_ = false;
    bool ray_tracing_pipeline_supported_ = false;
    bool invocation_reorder_supported_ = false;
    bool mesh_shader_supported_ = false;
    bool memory_budget_supported_ = false;
    bool memory_priority_supported_ = false;
    bool statistics_supported_ = false;
    bool conditional_rendering_supported_ = false;
    bool checkpoints_enabled_ = false;
    bool device_fault_enabled_ = false;
    OutputExtensions output_extensions_{};
    bool debug_labels_enabled_ = false;
    // El texto de VK_EXT_device_fault (vacio si no lo hay o no dice nada).
    std::string deviceFaultText() const;
    bool compat_mode_ = false;
    std::string compat_reason_;
    vk::PhysicalDeviceLimits limits_{};
    bool texture_compression_astc_supported_ = false;
    bool texture_compression_etc2_supported_ = false;
    std::string device_name_;
    std::uint32_t api_version_ = 0;
    std::vector<std::string> extra_extensions_;     // OpenXR
    std::vector<std::string> optional_extensions_;  // compartir memoria con un runtime de VR
    std::vector<std::string> enabled_extensions_;

    vk::raii::PipelineCache pipeline_cache_{nullptr};
    std::filesystem::path pipeline_cache_file_;
    std::filesystem::path pipeline_cache_ahead_file_;  // readPipelineCacheAhead
    std::future<std::vector<char>> pipeline_cache_ahead_;
    mutable std::mutex pipeline_cache_save_mutex_;
    mutable std::size_t pipeline_cache_saved_ = 0;  // bytes que hay en el disco (0 = no se sabe)
    bool pipeline_cache_trimmed_ = false;  // trimPipelineCache: al guardar, junto con la del disco
    // loadPipelineCache. (Tras la cache y el dispositivo: se espera antes de soltarlos.)
    void waitPipelineCache() const;
    mutable std::atomic<bool> pipeline_cache_loading_{false};
    mutable std::mutex pipeline_cache_load_mutex_;
    mutable std::future<void> pipeline_cache_loader_;
    mutable std::atomic<std::uint32_t> pipelines_created_{0};  // (tambien crean otros hilos)
    std::function<void(std::uint32_t)> pipeline_callback_;
    std::atomic<std::thread::id> pipeline_callback_thread_{};

    // --- Envios sin espera (submitAsync). Al final: se destruyen antes que
    // el pool y el dispositivo. ---
    struct AsyncSubmit {
        std::shared_ptr<GpuTicket> ticket;
        std::optional<vk::raii::CommandBuffers> commands;  // se libera con transient_mutex_
        std::vector<std::shared_ptr<const void>> keep_alive;
        bool upload = false;  // un lote de subida (submitUpload): se suelta en otro hilo
    };
    void releaseAsync(std::vector<AsyncSubmit>& finished) const;
    mutable std::mutex async_mutex_;
    mutable std::vector<AsyncSubmit> async_;

    // --- Tareas en segundo plano ---
    void stopTaskThread();
    mutable std::mutex task_mutex_;
    mutable std::condition_variable task_cv_;
    mutable std::condition_variable task_done_cv_;
    mutable std::deque<std::function<void()>> tasks_;
    mutable std::thread task_thread_;
    mutable bool task_stop_ = false;
    mutable std::atomic<int> tasks_in_flight_{0};
    TaskScheduler scheduler_;  // con task_mutex_

    // --- Hilos de streaming (runStreamingTask) ---
    void stopStreamingThreads();
    mutable std::mutex stream_mutex_;
    mutable std::condition_variable stream_cv_;
    mutable std::deque<std::function<void()>> stream_tasks_;
    mutable std::vector<std::thread> stream_threads_;
    mutable bool stream_stop_ = false;
    mutable int stream_active_ = 0;  // los de indice >= este no cogen tareas
    void growStreamingThreads(int count) const;  // con stream_mutex_
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_VULKAN_DEVICE_H
