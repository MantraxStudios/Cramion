#ifndef CRAMION_VK_VULKAN_RENDERER_H
#define CRAMION_VK_VULKAN_RENDERER_H

#include "CramionFX/vk/AirVolume.h"
#include "CramionFX/vk/VolumetricClouds.h"
#include "CramionFX/vk/CubeLut.h"
#include "CramionFX/vk/EnvironmentMap.h"
#include "CramionFX/vk/FrameBudget.h"
#include "CramionFX/vk/ComputePass.h"
#include "CramionFX/vk/FullscreenPass.h"
#include "CramionFX/vk/GBuffer.h"
#include "CramionFX/vk/GpuCulling.h"
#include "CramionFX/vk/GpuProfiler.h"
#include "CramionFX/vk/PostProcessSettings.h"
#include "CramionFX/vk/OverlayGeometry.h"
#include "CramionFX/vk/OverlayPass.h"
#include "CramionFX/vk/ParallelCommands.h"
#include "CramionFX/vk/ParticlePass.h"
#include "CramionFX/vk/SpritePass.h"
#include "CramionFX/vk/WorldUiPass.h"
#include "CramionFX/vk/FirePass.h"
#include "CramionFX/vk/FireVolumes.h"
#include "CramionFX/vk/PrecipitationPass.h"
#include "CramionFX/vk/WeaponTrailPass.h"
#include "CramionFX/vk/TerrainPass.h"
#include "CramionFX/vk/VoxelPass.h"
#include "CramionFX/vk/FoliagePass.h"
#include "CramionFX/scene/FoliageShadow.h"
#include "CramionFX/vk/FluidPass.h"
#include "CramionFX/vk/VfxPass.h"
#include "CramionFX/vk/VideoTextures.h"
#include "CramionFX/vk/BakedGi.h"
#include "CramionFX/vk/LightmapAtlas.h"
#include "CramionFX/vk/DecalAtlas.h"
#include "CramionFX/vk/WaterPass.h"
#include "CramionFX/vk/GpuTypes.h"
#include "CramionFX/vk/GraphicsSettings.h"
#include "CramionFX/vk/IblProbe.h"
#include "CramionFX/vk/LightingPass.h"
#include "CramionFX/vk/LocalShadowMaps.h"
#include "CramionFX/vk/PostProcessPass.h"
#include "CramionFX/vk/RayTracing.h"
#include "CramionFX/vk/ReflectionProbe.h"
#include "CramionFX/vk/RenderPipeline.h"
#include "CramionFX/vk/ShadowMap.h"
#include "CramionFX/vk/SsrPyramids.h"
#include "CramionFX/vk/SkinnedModel.h"
#include "CramionFX/vk/SkinnedPass.h"
#include "CramionFX/vk/TextureFiltering.h"
#include "CramionFX/vk/VirtualGeometry.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/VulkanDevice.h"
#include "CramionFX/vk/VulkanInstance.h"
#include "CramionFX/vk/VulkanSurface.h"
#include "CramionFX/vk/VulkanSwapchain.h"
#include "CramionFX/vk/VulkanTexture.h"
#include "CramionFX/vk/TemporalUpscalers.h"
#include "CramionFX/xr/XrSystem.h"

#include "CramionFX/core/Frustum.h"

#include <mutex>
#include <unordered_map>
#include "CramionFX/scene/LocalLightShadows.h"
#include "CramionFX/scene/RenderLayers.h"
#include "CramionFX/scene/ShadowCascades.h"
#include "CramionFX/vk/TransparentFog.h"  // Cramion 3.0 (v3-transparentes)
#include "CramionFX/vk/OitPass.h"         // Cramion 3.0 (v3-transparentes)

#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace cramion::scene {
class Camera;
class Scene;
struct Actor;
}
namespace cramion::asset {
struct ImageRgba8;
}
namespace cramion::gfx {

struct SurfacePipelines;
class SurfaceShaderBuilder;

// Renderizador diferido completo.
//
// Orden de inicializacion:
//   instancia -> superficie -> dispositivo -> swapchain -> G-buffer ->
//   pipelines -> descriptores -> comandos -> sincronizacion
//
// Cada frame se dibuja en estas pasadas:
//   1. Sombras:      la escena se dibuja desde el sol, una vez por cascada,
//                    guardando solo profundidad (CSM). Despues, desde cada
//                    foco y cada cara del cubo de las luces puntuales con
//                    sombra, pero solo si la luz ha cambiado (cache).
//   2. Geometria:    los modelos se escriben en el G-buffer (albedo, normal,
//                    material, profundidad). No se evalua ninguna luz. Los
//                    escenarios se descartan en la GPU (GpuCulling): campo de
//                    vision y oclusion con una piramide Hi-Z en dos fases, y se
//                    dibujan con una llamada indirecta por material.
//   3. Cielo:        dispersion atmosferica (Rayleigh + Mie + ozono) sobre una
//                    LUT pequena con la radiancia del cielo en cada direccion.
//                    De ella sale el IBL (compute): cubo de entorno
//                    prefiltrado por rugosidad e irradiancia en armonicos.
//   4. SSAO:         oclusion ambiental de pantalla a partir del depth y las
//                    normales del G-buffer.
//      SSGI:         luz rebotada: rayos por el depth buffer que recogen la
//                    imagen iluminada del frame anterior (media resolucion).
//      SSR:          reflejos de pantalla sobre las superficies poco rugosas,
//                    con la misma imagen del frame anterior. Donde no
//                    encuentra nada (lo que no esta en pantalla) se refleja
//                    la sonda de reflexion.
//   5. Iluminacion:  un triangulo a pantalla completa lee el G-buffer y acumula
//                    el cielo, el sol (consultando las cascadas), las luces
//                    puntuales y los focos (con sus propios mapas) con una
//                    BRDF fisica, sobre una imagen HDR (RGBA16F). El ambiente,
//                    la niebla y los reflejos salen de la LUT del cielo.
//   6. Bloom:        cadena de mitades de resolucion (bajada con filtro de 13
//                    muestras, subida con tienda 3x3 aditiva).
//   7. Rayos de luz: desenfoque radial del cielo hacia el sol (media resolucion).
//   8. Exposicion:   histograma de luminancia + promedio con adaptacion
//                    temporal (compute), como la auto-exposicion de Unreal.
//   9. Composicion:  HDR + bloom + rayos -> exposicion -> ACES -> gradacion ->
//                    gamma, sobre una imagen de 8 bits.
//  10. Post-proceso: FXAA sobre esa imagen -> imagen de la swapchain. Sin esta
//                    pasada todos los bordes quedan en escalera, porque un
//                    diferido no puede usar MSAA de forma asequible.
//
// Sonda de reflexion: cuando la camara se aleja de la sonda o el sol se mueve,
// durante seis frames se dibuja ademas una cara del cubo desde la sonda (pasos
// 1 a 5, sin la luz del frame anterior) y al final se prefiltra. Mientras
// tanto se sigue usando la captura anterior.
// Como se dibuja la vista Escena del editor (menu de Unity: Shaded,
// Wireframe, Shaded Wireframe; mas Unlit). La vista Juego, el juego y las
// Render Textures siempre Lit.
enum class SceneDrawMode : int {
    Lit = 0,           // con luz (normal)
    Unlit = 1,         // solo el color de los materiales, sin luz ni sombras
    Wireframe = 2,     // solo las lineas de la geometria
    LitWireframe = 3,  // con luz y las lineas de las mallas encima
    // Vistas de depuracion de los lightmaps (sin luz, exposicion 1; magenta
    // oscuro = sin lightmap): la irradiancia horneada, la visibilidad del sol
    // y un tablero por texel del atlas (densidad de las UV2).
    LightmapIrradiance = 4,
    SunVisibility = 5,
    LightmapUv = 6,
    // El color de vertice de los modelos (sin luz; magenta oscuro = el modelo
    // no lo trae): la misma tuberia que las vistas de los lightmaps.
    VertexColor = 7,
    // Geometria virtualizada: un color por cluster, o por nivel de detalle (del
    // rojo, la malla original, al azul y al violeta, lo mas simple). Lo demas, con
    // su color de vertice (magenta oscuro si no tiene).
    VirtualClusters = 8,
    VirtualLevels = 9,
};

// Color del cielo (componente Sky, sin HDR). Colores en sRGB 0..1; el
// renderizador los pasa a lineal. mode: 0 fisico, 1 degradado de tres
// colores, 2 degradado por paradas. Se aplica en la LUT del cielo
// (sky_lut.frag), asi que el fondo, la niebla, los reflejos y el IBL salen
// del mismo color.
struct SkyColorSettings {
    static constexpr std::size_t kMaxStops = 8;
    struct Stop {
        float elevation = 0.0f;  // grados (-90..90)
        core::Vec3 color{1.0f, 1.0f, 1.0f};
    };
    int mode = 0;
    core::Vec3 zenith{0.24f, 0.47f, 0.85f};
    core::Vec3 horizon{0.75f, 0.85f, 0.95f};
    core::Vec3 ground{0.38f, 0.36f, 0.33f};
    float curve = 3.0f;
    float intensity = 1.0f;
    float blend = 1.0f;  // 0 fisico .. 1 solo los colores
    core::Vec3 sun_tint{1.0f, 1.0f, 1.0f};
    float sun_halo = 1.0f;
    bool time_colors = false;
    core::Vec3 sunset_zenith{0.20f, 0.24f, 0.48f};
    core::Vec3 sunset_horizon{1.0f, 0.55f, 0.30f};
    core::Vec3 sunset_ground{0.26f, 0.19f, 0.16f};
    core::Vec3 night_zenith{0.01f, 0.015f, 0.04f};
    core::Vec3 night_horizon{0.04f, 0.05f, 0.09f};
    core::Vec3 night_ground{0.02f, 0.02f, 0.025f};
    std::vector<Stop> stops;  // ordenadas por altura (hasta kMaxStops)
};

// Los semiejes de la caja de un objeto en el mundo, en partes de su radio (65535
// = el radio; hacia arriba). Sin decir nada, los tres: cuenta la esfera.
struct BoxShape {
    std::uint16_t x = 65535, y = 65535, z = 65535;
    static BoxShape of(const core::Aabb& box, const core::Vec3& center, float radius) {
        const auto part = [&](float low, float high, float middle) {
            const float half = std::max(std::abs(low - middle), std::abs(high - middle));
            return static_cast<std::uint16_t>(radius > 0.0f ? std::min(std::ceil(half / radius * 65535.0f), 65535.0f) : 65535.0f);
        };
        return BoxShape{part(box.min.x, box.max.x, center.x), part(box.min.y, box.max.y, center.y), part(box.min.z, box.max.z, center.z)};
    }
};

class VulkanRenderer {
public:
    // Niveles de la cadena de bloom (debe coincidir con kBloomLevels de
    // composite.frag). El primero es la mitad de la pantalla.
    static constexpr std::uint32_t kBloomLevels = 6;

    static constexpr vk::Format kHdrFormat = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format kLdrFormat = vk::Format::eR8G8B8A8Unorm;
    static constexpr vk::Format kSsaoFormat = vk::Format::eR16G16Sfloat;
    static constexpr vk::Format kGtaoFormat = vk::Format::eR16G16B16A16Sfloat;
    // Mascara reactiva de FSR 3 (upscaler_reactive.frag).
    static constexpr vk::Format kReactiveFormat = vk::Format::eR8Unorm;
    static constexpr vk::Extent2D kSkyLutExtent{256, 128};

    VulkanRenderer() = default;
    ~VulkanRenderer();

    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;

    void initialize(const EngineInfo& info, NativeWindow window, std::uint32_t width,
                    std::uint32_t height);
    void shutdown();

    // Progreso de initialize() (0..1 y que se esta haciendo): para la pantalla
    // de carga mientras se compilan los shaders. Se llama desde initialize().
    void setLoadingCallback(std::function<void(float, const char*)> callback) { loading_callback_ = std::move(callback); }
    // Los ajustes del juego (setGraphicsSettings y compania), puestos desde dentro de
    // initialize en cuanto se sabe que GPU es (hardwareProfile) y antes de crear la
    // swapchain, las sombras y los destinos: puestos despues hay que rehacerlos.
    void setSetupCallback(std::function<void()> callback) { setup_callback_ = std::move(callback); }
    // Pantalla de arranque mientras se crea el renderizador (Android y Linux;
    // en Windows la pinta la ventana de arranque del juego, SplashWindow).
    // Con una imagen puesta ANTES de initialize(), cada aviso de progreso
    // (el de setLoadingCallback) tambien la presenta en la ventana en cuanto
    // existe la swapchain: la imagen como el banner del juego (cubriendo la
    // ventana sobre `background`) y una barra de progreso abajo. Solo copias
    // (vkCmdBlitImage), sin pipelines: se ve mientras se compilan los
    // shaders, que en un movil y la primera vez es lo que mas tarda (antes,
    // pantalla negra). Mientras dura, las imagenes de la swapchain llevan
    // tambien el uso de destino de copias; initialize() la suelta al acabar y
    // rehace la swapchain sin el (VulkanRendererSplash.cpp).
    void setSplashImage(std::vector<std::uint8_t> rgba, std::uint32_t width, std::uint32_t height,
                        std::array<std::uint8_t, 3> background);

    // Sube a la GPU los modelos con esqueleto de la escena (mallas, texturas y
    // materiales). Sus instancias (Scene::actors) se dibujan cada frame.
    void uploadModels(const scene::Scene& scene);
    // Solo el modelo `index` de la escena (nuevo al final o cambiado): sin
    // parar la GPU ni resubir lo demas. Para las mallas creadas por codigo
    // (el trazado de rayos no las ve hasta la siguiente uploadModels).
    void uploadModel(const scene::Scene& scene, std::uint32_t index);
    // Pantalla de carga (no corre nada mas): uploadNewModels sube mas
    // modelos a la vez, con mas hilos de streaming. false: los de siempre
    // (3: el juego corre y cada uno es un modelo entero en memoria).
    void setLoadingBoost(bool on);
    // DLSS aun arranca en su hilo y se pidio: mientras, la imagen va con TAA (la
    // pantalla de carga no se quita hasta que termine).
    bool upscalerStarting() const { return dlss_awaited_ && dlss_.starting(); }
    // Igual, pero en los hilos de streaming (recarga en caliente de assets):
    // mientras se hace se sigue viendo el de antes y entra al terminar, sin
    // esperar a la GPU, con el detalle de texturas que ya tenia. Fuera de la
    // GPU (streaming) no hace nada: vuelve solo con los datos nuevos. Lo que
    // aun no se subio lo sube la cola normal. Llamarlo despues de cambiar el
    // modelo (Scene::replaceModel), que espera y tira la subida de antes.
    // (Los trabajos terminados entran en streamModels, en los frames que se
    // presentan.)
    void reuploadModelAsync(const scene::Scene& scene, std::uint32_t index);
    // Lo nuevo de la escena (de uploadedModelCount() en adelante) a la GPU en
    // hilos aparte: cada llamada mete en orden lo que ya esta listo y lanza lo
    // siguiente, sin esperar nunca. Si la escena se vacio (otra escena), suelta
    // lo de la anterior. Para cargar escenas sin congelar el editor.
    void uploadNewModels(const scene::Scene& scene);
    // Modelos de la escena que ya estan en la GPU (los primeros N, en orden):
    // los de despues aun no se dibujan. Para subir lo nuevo poco a poco con
    // uploadModel(scene, uploadedModelCount()).
    std::uint32_t uploadedModelCount() const { return static_cast<std::uint32_t>(skinned_models_.size()); }
    // Pipeline PSX con tope de triangulos: aun faltan modelos por recortar (se
    // ven enteros hasta entonces). Una pantalla de carga puede esperarlos.
    bool psxMeshesPending() const { return !psx_mesh_jobs_.empty(); }

    // --- Streaming de la memoria de video (residencia de los modelos) ---
    // Un modelo cuyas instancias llevan `idle_seconds` midiendo menos de
    // `min_pixels` en pantalla (no se ven) sale de la GPU: sus mallas y
    // texturas se liberan. Vuelve solo (en segundo plano, un poco cada frame)
    // en cuanto alguna se acerca. Nada visible desaparece.
    void setModelStreaming(bool enabled, float min_pixels, float idle_seconds) {
        model_streaming_ = enabled;
        streaming_min_pixels_ = std::max(min_pixels, 0.05f);
        streaming_idle_seconds_ = std::max(idle_seconds, 0.5f);
    }
    // Con la VRAM por debajo del 60 % del presupuesto, lo que no se ve espera
    // al menos esto antes de salir (0 = solo IdleSeconds). Por encima del 80 %
    // sale lo menos visto aunque no lleve IdleSeconds (ver streamModels).
    void setModelStreamingRelaxed(float seconds) { streaming_relaxed_seconds_ = std::max(seconds, 0.0f); }
    // Streaming de texturas por mips: cada modelo sube sus texturas al
    // detalle que pide su tamano en pantalla (sube enseguida, baja tras unos
    // segundos pequeno). `bias` > 0 = menos detalle (memoria), < 0 = mas.
    void setTextureStreaming(bool enabled, int bias) {
        texture_streaming_ = enabled;
        texture_lod_bias_ = std::clamp(bias, -3, 3);
    }
    // Texturas no subidas por el streaming (estadistica, MB aprox.).
    int modelTextureLod(std::uint32_t index) const {
        return index < skinned_models_.size() ? skinned_models_[index].textureLod() : 0;
    }

    bool modelResident(std::uint32_t index) const {
        return index < skinned_models_.size() && (index >= model_evicted_.size() || !model_evicted_[index]);
    }
    // Algun hilo de streaming esta subiendo (o tiene en cola) ese modelo: sus
    // datos de la CPU no se pueden tocar sin esperarlo (Scene::modelData).
    bool modelUploading(std::uint32_t index) const { return modelJobPending(index); }
    std::uint32_t evictedModelCount() const;

    // Dibuja un frame de la escena indicada.
    // `present` = false: dibuja la vista (a su imagen de vista) sin
    // presentarla ni la interfaz: el editor la usa para la segunda vista.
    // Si la GPU se pierde (vk::DeviceLostError, o una fence que agota su tope)
    // escribe el informe (VulkanDevice::reportDeviceLost: marcas y
    // VK_EXT_device_fault), llama al aviso de VulkanDevice::setDeviceLostHandler
    // (autoguardado) y relanza la excepcion. Despues no dibuja nada.
    void drawFrame(const scene::Scene& scene, bool present = true);
    bool deviceLost() const { return VulkanDevice::deviceLostOccurred(); }
    // Ayudas del editor (contorno, gizmos, picking): solo en la vista Escena.
    void setEditorHelpersEnabled(bool enabled) { editor_helpers_ = enabled; }

    void onResize(std::uint32_t width, std::uint32_t height);
    // Android: la app pasa a segundo plano y el sistema se lleva la ventana.
    // releaseSurface() suelta la swapchain y la superficie en el momento (los
    // frames siguientes no dibujan); replaceWindow() crea las de la ventana
    // nueva al volver. Texturas, modelos y pipelines siguen en la GPU.
    void releaseSurface();
    void replaceWindow(NativeWindow window, std::uint32_t width, std::uint32_t height);
    // Tamano al que se dibuja la escena (la imagen de salida, antes de la
    // interfaz). 0 x 0 = el de la ventana (el juego). El editor pide el de su
    // panel de vista (Free Aspect) o el de la proporcion elegida; se aplica
    // en applyPendingResize, sin rehacer la swapchain.
    void setViewExtent(std::uint32_t width, std::uint32_t height);
    vk::Extent2D requestedViewExtent() const { return view_extent_request_; }

    // Recrea ya la swapchain y las imagenes si la ventana cambio de tamano
    // (si no, lo hace drawFrame, que entonces se salta ese frame). Una UI que
    // muestra sceneImageView() debe llamarlo ANTES de construir su frame,
    // para no apuntar a una imagen que se va a destruir. true = se recreo.
    bool applyPendingResize();
    void waitIdle() const;
    // Espera solo a los frames en vuelo (sus fences, con tope), no a toda la
    // GPU: las subidas del streaming y la cola de transferencia siguen. Para
    // reescribir un descriptor set compartido por todos los frames (los de
    // material de las Render Textures). Fuera de drawFrame.
    void waitFramesInFlight() const;

    // --- Ajustes de sombras ---
    void setShadowsEnabled(bool enabled) {
        if (enabled != shadows_enabled_) budget_.reset();
        shadows_enabled_ = enabled;
    }
    // Configuracion grafica: escalador (TAA, FSR, DLSS), resolucion interna,
    // nitidez y vsync. Si cambia la resolucion se rehacen los destinos al
    // final del frame.
    void setGraphicsSettings(const GraphicsSettings& settings);
    // Los del usuario (los que se guardan). Los que se usan de verdad pueden
    // llevar la resolucion bajada por el presupuesto adaptativo.
    const GraphicsSettings& graphicsSettings() const { return user_graphics_; }
    const GraphicsSettings& effectiveGraphicsSettings() const { return graphics_; }
    // Tope de FPS del juego (Graphics "fps_limit", 0 = sin tope). El
    // presupuesto adaptativo apunta al menor de target_fps y el tope: si no,
    // sin profiler de GPU mediria la espera del tope como frame lento y
    // bajaria la calidad sin motivo. En VR manda el casco.
    void setFrameRateCap(float fps);

    // --- Salida de imagen (VulkanRendererOutput.cpp, DisplayOutput.h) ---
    // Las CVars render.output.LowLatency / render.output.Hdr: -1 = lo que
    // diga el ajuste grafico (low_latency / hdr_output); 0.. = ese modo.
    void setOutputOverrides(int low_latency, int hdr_output);
    // Llamar al empezar cada frame del bucle, ANTES de leer la entrada: con
    // baja latencia es donde se espera (Reflex duerme, Anti-Lag 2 marca la
    // entrada, present_wait espera a la presentacion). Si nadie la llama,
    // drawFrame lo hace al principio (menos ganancia: la entrada ya se leyo).
    void beginLatencyFrame();
    // NVIDIA Reflex: el indicador de latencia (la marca TRIGGER_FLASH, la que
    // mide el "Reflex Latency Analyzer" del monitor) en el frame de ahora.
    // Llamar al leer el clic izquierdo. Sin Reflex, o con el ajuste
    // GraphicsSettings::latency_flash apagado (por defecto), no hace nada.
    void latencyTriggerFlash();
    // El tope de FPS (setFrameRateCap) ya lo aplica el driver en la espera de
    // baja latencia, antes de leer la entrada (Reflex: minimumIntervalUs;
    // Anti-Lag 2: maxFPS): el bucle del juego no debe esperar otra vez al
    // final del frame. Sin baja latencia, false (como siempre).
    bool frameRateCapByDriver() const;
    struct OutputStatus {
        LowLatencyMode low_latency = LowLatencyMode::Off;  // el que se usa
        LatencyBackend backend = LatencyBackend::None;
        OutputEncoding encoding = OutputEncoding::Sdr;
        bool hdr_fell_back = false;  // se pidio HDR y la pantalla no lo da
        float latency_ms = 0.0f;     // media (0 = sin medidas)
        float latency_last_ms = 0.0f;
        std::size_t latency_samples = 0;
        bool latency_measured = false;  // false: estimada (sin present_wait ni Reflex)
        bool color_lut_loaded = false;  // hay una LUT .cube en uso
        // Con Reflex: la latencia del PC y por donde se va (media movil; 0
        // muestras sin Reflex).
        LatencyBreakdown breakdown{};
    };
    OutputStatus outputStatus() const;

    // --- Presupuesto adaptativo (FrameBudget.h) ---
    const HardwareProfile& hardwareProfile() const { return hardware_; }
    const FrameBudget& frameBudget() const { return budget_; }
    // Resolucion del mapa de sombras del sol en uso (por cascada).
    std::uint32_t shadowResolution() const { return shadow_map_.resolution(); }
    // Lado maximo de las texturas de los modelos en uso (0 = sin limite).
    std::uint32_t textureSizeLimit() const { return desiredTextureSize(); }
    // Filtrado de las texturas que se pide (GraphicsSettings::texture_filtering
    // y texture_lod_bias, o el del perfil): se aplica al empezar el frame.
    TextureFiltering textureFiltering() const { return desiredTextureFiltering(); }
    // Anisotropico con texture_filtering = 0 (segun el perfil del PC).
    std::uint32_t autoTextureAnisotropy() const;
    // El maximo de la GPU (1 si no admite anisotropico).
    std::uint32_t maxTextureAnisotropy() const;
    // Objetos de menos de un pixel que no se dibujaron el ultimo frame.
    std::uint32_t culledSmallActors() const { return culled_small_; }
    std::uint32_t culledFarActors() const { return culled_far_; }  // NOCHE-PERF
    // Luces locales que fueron por clusteres el ultimo frame de pantalla (las
    // que tocan la vista y no caben entre las 32 puntuales y 8 focos principales).
    std::uint32_t clusteredLights() const { return cluster_light_count_; }
    // Resolucion a la que se dibuja la escena (la de pantalla por la escala).
    vk::Extent2D renderExtent() const { return render_extent_; }
    bool shadowsEnabled() const { return shadows_enabled_; }
    // Sombras del sol/luna (la luz direccional con "Proyecta sombras").
    void setSunShadowsEnabled(bool enabled) { sun_shadows_ = enabled; }
    // Cuanto oscurece la sombra del sol (0..1, Strength de la luz direccional).
    void setSunShadowStrength(float strength) { sun_shadow_strength_ = strength; }
    bool sunShadowsEnabled() const { return sun_shadows_; }

    // Pinta cada cascada de un color, como el visualizador de cascadas de
    // Unreal: sirve para comprobar el reparto del frustum.
    void setCascadeDebug(bool enabled) { cascade_debug_ = enabled; }
    bool cascadeDebug() const { return cascade_debug_; }

    scene::ShadowCascades& shadowCascades() { return cascades_; }
    // Sombras lejanas en uso (Ventana > Graficos): 0 niveles = no hay.
    std::uint32_t farShadowLevelCount() const { return far_level_count_; }
    const scene::FarShadowLevel& farShadowLevel(std::uint32_t level) const { return far_levels_[level]; }

    // --- Accesibilidad (encima del post-proceso de la escena) ---
    // Filtro de daltonismo: 0 ninguno, 1 protanopia, 2 deuteranopia,
    // 3 tritanopia, 4 acromatopsia. correct = corrige los colores para quien
    // lo tiene (daltonizar); false = simula como lo ve (para disenar).
    // reduce_motion quita motion blur, distorsion de lente y aberracion.
    struct AccessibilityFilter {
        int colorblind_mode = 0;
        float colorblind_strength = 1.0f;
        bool colorblind_correct = true;
        bool reduce_motion = false;
    };
    void setAccessibility(const AccessibilityFilter& filter) { accessibility_ = filter; }
    const AccessibilityFilter& accessibility() const { return accessibility_; }

    // --- Volumenes de niebla (como el Local Volumetric Fog de Unity) ---
    // Cajas o esferas con su densidad y color dentro de la luz volumetrica
    // (necesita "Luz volumetrica" encendida). Hasta kMaxFogVolumes.
    struct FogVolume {
        core::Mat4 world = core::Mat4::identity();  // caja de 1 m (o esfera de 1 m de diametro) escalada
        core::Vec3 color{1.0f, 1.0f, 1.0f};          // sRGB
        float density = 0.05f;                       // 1/m
        int shape = 0;                               // 0 caja, 1 esfera
        float edge_falloff = 0.3f;                   // 0 = borde duro, 1 = todo degradado
        float noise = 0.5f;                          // 0 = densidad uniforme
        float noise_scale = 0.3f;                    // 1/m
        float height_fade = 0.0f;                    // 0 = igual en toda la altura, 1 = casi toda abajo
    };
    void setFogVolumes(std::vector<FogVolume> volumes) { fog_volumes_ = std::move(volumes); }
    // Estelas de las armas de este frame, ya en triangulos (componente WeaponTrail).
    void setWeaponTrails(std::vector<WeaponTrailVertex> vertices) { weapon_trails_ = std::move(vertices); }

    // --- Sondas dinamicas (DDGI) ---
    // Con iluminacion horneada y trazado de rayos: las sondas se actualizan
    // en tiempo real (`per_frame` cada frame), asi siguen a la hora del dia, a
    // las luces y a lo que se mueve. Sin rayos se quedan como se hornearon.
    // Pruebas de rendimiento (CVar render.debug.Skip): mascara de lo que no se
    // dibuja (1 voxeles, 2 actores animados, 4 iluminacion, 8 escenario,
    // 16 terreno, 32 vegetacion, 64 agua/vidrio/liquidos, 128 particulas/VFX).
    void setDebugSkip(std::uint32_t mask) { debug_skip_ = mask; }
    // NOCHE-PERF: en el movil (perfil movil), los actores cuyo borde queda mas
    // lejos que esto (m) no se dibujan ni dan sombra (CVar render.mobile.ActorDistance;
    // el juego la pone a la distancia de los bloques: mas alla no hay suelo). 0 = todos.
    void setMobileActorDistance(float meters) { mobile_actor_distance_ = std::max(meters, 0.0f); }
    // MALLAS-DETALLE: detalle de los actores (CVar render.actors.Detail; 0 Bajo, 1 Medio, 2 Alto = como siempre).
    // Bajo: las piezas que se ven de menos de 3 px (ojos, ribetes y adornos de los personajes de cubos lejanos) no
    // se dibujan ni dan sombra; Medio: menos de 1.5 px, con su sombra. Con histeresis, como el corte de siempre.
    void setActorDetail(int level) { actor_detail_ = std::clamp(level, 0, 2); }
    int actorDetail() const { return actor_detail_; }
    void setDynamicProbes(bool enabled, std::uint32_t per_frame) {
        dynamic_probes_ = enabled;
        dynamic_probes_per_frame_ = std::clamp<std::uint32_t>(per_frame, 16, 8192);
    }
    bool dynamicProbesActive() const;

    // --- Post-proceso (como el Volume de Unity) ---
    // PostProcessSettings es la unica fuente de verdad: setPostProcess() lo
    // cambia entero y los setters sueltos de abajo cambian un campo. Todo se
    // aplica en el frame siguiente.
    void setPostProcess(const PostProcessSettings& settings) {
        // Se prendio algo que el presupuesto adaptativo puede apagar: lo que
        // habia bajado de eso vuelve para que el cambio se vea ya. Reinicio
        // entero (medir desde el principio) como mucho cada 10 s: la mezcla de
        // volumenes llama aqui en cada frame y lo reiniciaba sin parar.
        budget_.qualityRaised(postLeversRaised(user_post_, settings));
        user_post_ = settings;
        post_ = mobilePost(budget_.apply(settings));
    }
    // Perfil movil (el juego en Android): -1 apagado; 0 Baja, 1 Media, 2 Alta,
    // 3 Ultra. Por debajo de Ultra se apagan los efectos que una GPU de movil
    // no aguanta (desenfoques, volumetrica, GI y reflejos de pantalla...),
    // mas cuanto mas baja la calidad, aunque la escena los pida.
    void setMobileProfile(int level) {
        mobile_level_ = level;
        // La resolucion en el movil ya la limitan la pantalla del juego
        // (Window::setMaxShortSide) y el escalado del preset: el presupuesto
        // no empieza bajandola mas (con los tres juntos se quedaba en un
        // tercio, borrosa). Si no llega a los FPS, la baja el.
        if (level >= 0) budget_.setStartLevel(Lever::RenderScale, 0);
        post_ = mobilePost(budget_.apply(user_post_));
        // Calidad de texturas del movil (desiredTextureSize): para lo que se
        // cargue a partir de ahora.
        asset::setMaxTextureSize(desiredTextureSize());
        // Otro mapa de sombras (el del movil): se rehace con los destinos.
        if (initialized_ && shadowMapOutdated()) {
            shadow_map_dirty_ = true;
            settings_dirty_ = true;
        }
        // Otro anisotropico con texture_filtering = 0 (el del movil).
        texture_filtering_dirty_ = true;
    }
    int mobileProfile() const { return mobile_level_; }
    PostProcessSettings mobilePost(PostProcessSettings p) const {
        // Dentro del agua no hay niebla ni luz volumetrica del aire: el agua tiene las suyas
        // (water_common.glsl). Con las dos, lo de alrededor salia gris y plano.
        if (water_pass_.depthOf(camera_position_) > 0.15f) {
            p.fog_density = 0.0f;
            p.volumetric_density = 0.0f;
            p.aerial_perspective = 0.0f;
            p.light_shafts = false;  // (los del cielo de la pantalla: los suyos van por el agua)
        }
        // Modo compatible (VulkanCompat.h): su iluminacion no tiene luz
        // volumetrica (16 texturas por shader), asi que no se calcula.
        if (device_.compatMode()) p.volumetric_light = false;
        if (simpleLighting()) {
            // UNLIT, PSX: nada de lo que su iluminacion no lee ni de los efectos caros de pantalla.
            p.ambient_occlusion = false;
            p.global_illumination = false;
            p.reflections = false;
            p.contact_shadows = false;
            p.volumetric_light = false;
            p.light_shafts = false;
            p.bloom = false;
            p.lens_flare = 0.0f;
            p.motion_blur = false;
            p.depth_of_field = false;
            p.chromatic_aberration = 0.0f;
            p.film_grain = 0.0f;
        }
        if (psx()) {
            // El PSX lleva su propio post-procesado (PsxPostSettings): del
            // realista quedan la exposicion y el tono, y lo demas si se pide.
            p.lens_distortion = 0.0f;
            if (!p.psx.scene_grading) {
                const PostProcessSettings plain;
                p.temperature = p.tint = p.vibrance = 0.0f;
                p.contrast = p.saturation = 1.0f;
                p.color_filter = plain.color_filter;
                p.lift = plain.lift;
                p.gamma = plain.gamma;
                p.gain = plain.gain;
                p.color_lut_intensity = 0.0f;  // (la LUT sigue cargada para la vuelta)
                p.vignette = false;
            }
        }
        if (mobile_level_ < 0 || mobile_level_ >= 3) return p;
        p.motion_blur = false;
        p.depth_of_field = false;
        p.volumetric_light = false;
        if (mobile_level_ <= 1) {
            p.global_illumination = false;
            p.reflections = false;
            p.contact_shadows = false;
            p.light_shafts = false;
        }
        if (mobile_level_ == 0) {
            p.ambient_occlusion = false;
            // Sin bloom: con el, la cadena corta de FSR 1 (composicion a la
            // resolucion interna) no se puede usar y todo el post-proceso iba
            // a la resolucion de pantalla (bloom + composicion: 17 ms en una
            // Mali-G52).
            p.bloom = false;
            // (El FXAA lo decide el juego: opcion Anti-Aliasing, apagada por
            // defecto en el movil.)
            p.lens_flare = 0.0f;
            p.chromatic_aberration = 0.0f;
            p.film_grain = 0.0f;
        }
        return p;
    }
    const PostProcessSettings& postProcess() const { return post_; }
    // El usuario toco la calidad (Inspector, presets): el presupuesto
    // adaptativo devuelve lo que habia bajado y vuelve a medir.
    void resetAdaptiveBudget() { budget_.reset(); }
    // Iluminacion ligera (LightingPass: sin sombras suaves de contacto del sol
    // ni oclusion del cielo desde arriba): la pide el presupuesto adaptativo
    // (palanca Lighting, de salida en los PC de gama baja) o se fuerza aqui
    // (pruebas, preset Baja).
    void setLiteLightingForced(bool lite) { lite_lighting_forced_ = lite ? 1 : 0; }
    void clearLiteLightingForced() { lite_lighting_forced_ = -1; }
    // -1 = lo decide el presupuesto, 0 = completa, 1 = ligera.
    int liteLightingForced() const { return lite_lighting_forced_; }
    // UNLIT: modo de dibujo del juego para equipos de gama ultra baja (Graphics "draw_mode" = "unlit",
    // CVar render.Unlit). El color de los materiales con una luz minima (lighting_unlit.frag: ambiente
    // del cielo, Lambert del sol sin sombras, la luz de los bloques que va en el vertice y la emision).
    // No se calculan: sombras del sol (cascadas) ni de las luces locales, SSAO, GI (SSGI, sondas,
    // horneada), trazado de rayos y path tracing, reflejos (SSR, sonda de reflexion), nubes
    // volumetricas y su sombra, luz volumetrica, oclusion del cielo, bloom, rayos de luz, desenfoques
    // ni escaladores temporales (TAA, FSR 3, DLSS: FSR 1 si se escala). El cielo y el IBL se rehacen
    // 1 de cada 30 frames; el agua y los bloques, en su calidad minima. Al momento, en cualquier vista
    // menos los modos de depuracion de la vista Escena del editor (Unlit, Wireframe, lightmaps).
    void setGameUnlit(bool unlit);
    bool gameUnlit() const { return game_unlit_; }
    // Con que pipeline se dibuja la escena (RenderPipeline.h): el realista de
    // siempre o el PSX. En marcha y al momento, sin recargar la escena, los
    // modelos ni las texturas; en el PSX no se calcula lo que no ensena (GI,
    // rayos, reflejos, oclusion, TAA, bloom...) y al volver sigue con los
    // ajustes que tenia. Vale para todas las vistas (en el casco, con la
    // resolucion del ojo). Los modos de depuracion de la vista Escena (Unlit,
    // Wireframe, lightmaps) se dibujan como siempre. VulkanRendererPsx.cpp.
    // La primera vez que se pide el PSX sus shaders se compilan en segundo plano y,
    // hasta que estan (con el controlador frio, un par de segundos), se sigue
    // dibujando con el realista: el juego no se para. Con `wait` (o antes del
    // primer frame) se espera a que esten.
    void setRenderPipeline(RenderPipeline pipeline, bool wait = false);
    // Con el que se dibuja ahora, y si el que se pidio todavia se esta preparando.
    RenderPipeline renderPipeline() const { return pipeline_; }
    bool renderPipelinePending() const { return wanted_pipeline_ != pipeline_; }
    // Los mandos del PSX (con sus limites, clampPsxSettings). Tambien en marcha.
    void setPsxSettings(const PsxSettings& settings);
    const PsxSettings& psxSettings() const { return psx_; }
    bool liteLighting() const {
        if (lite_lighting_forced_ >= 0) return lite_lighting_forced_ != 0;
        return !budget_suspended_ && budget_.enabled() && budget_.level(Lever::Lighting) > 0;
    }
    // Grabacion (modo cine del editor): tiempo fijo por frame (< 0 = el reloj
    // real) para que el viento, el agua y las nubes avancen igual aunque cada
    // frame tarde en capturarse, y sin presupuesto adaptativo (calidad maxima).
    void setFrameDeltaOverride(float seconds) { frame_delta_override_ = seconds; }
    void setBudgetSuspended(bool suspended) {
        budget_suspended_ = suspended;
        if (suspended) budget_.reset();
    }
    // Pruebas (cramion_render_bench --budget-level): el nivel de salida de una
    // palanca del presupuesto adaptativo; con setBudgetSuspended(true) se
    // queda ahi (el gobernador no la mueve). Con RenderScale: la resolucion
    // interna que bajaria el presupuesto encima de la del usuario.
    void setBudgetStartLevel(Lever lever, std::uint8_t level) {
        budget_.setStartLevel(lever, level);
        if (initialized_) applyEffectiveGraphics();
    }

    // --- Picking por ID en la GPU (el clic del editor) ---
    // Pide que objeto se ve en el pixel (x, y) de la imagen de la escena: en
    // el siguiente frame se dibujan los actores en una imagen de IDs solo en
    // ese pixel (con la profundidad del G-buffer: exacto, con la forma real
    // del objeto y lo que tapa a lo que). El resultado llega unos frames
    // despues (cuando la GPU termina): takePickResult() lo devuelve una vez.
    struct PickResult {
        bool hit = false;
        std::uint32_t actor = 0;  // indice en scene.actors()
        std::uint32_t material = 0;  // hueco de material (del modelo) bajo el pixel
        std::uint32_t x = 0;
        std::uint32_t y = 0;
    };
    void requestPick(std::uint32_t x, std::uint32_t y);
    // Cambia en vivo los factores (color, metal, rugosidad, emision) de un
    // material ya subido; texturas, tiling y transparencia necesitan volver
    // a subir el modelo (uploadModels).
    void updateModelMaterial(std::uint32_t model, std::uint32_t material, const asset::MaterialData& data);

    // Tiempo de CPU de cada fase de drawFrame (sumado si se dibuja mas de una
    // vista en el frame). takeFrameTimings() lo devuelve y lo pone a cero: el
    // editor lo usa para explicar los frames lentos.
    struct FrameTimings {
        float fence_wait_ms = 0.0f;  // esperando a que la GPU acabe el frame anterior
        float actors_ms = 0.0f;      // updateActors: actores, huesos, clusteres, TLAS
        float probe_ms = 0.0f;       // captura de la sonda de reflexion
        float acquire_ms = 0.0f;     // imagen de la swapchain
        float uniforms_ms = 0.0f;
        float record_ms = 0.0f;      // grabar los comandos
        float submit_ms = 0.0f;      // enviar y presentar
        float present_ms = 0.0f;     // de submit_ms, lo que tarda presentKHR
        float upload_ms = 0.0f;      // uploadModels / uploadModel (subir mallas y texturas)
        int uploads = 0;
        // Dentro de actors_ms (para atribuir los tirones): streaming de la
        // GPU, buffers del culling, escena de rayos (con sus reconstrucciones)
        // y su TLAS. Fuera: vegetacion y terreno subidos en segundo plano.
        float stream_ms = 0.0f;
        float culling_ms = 0.0f;
        float rt_scene_ms = 0.0f;
        float rt_tlas_ms = 0.0f;
        float async_poll_ms = 0.0f;
        // Tiempo de CPU de grabar cada pase (nombre de la marca de la GPU).
        std::vector<std::pair<std::string, float>> passes;
    };
    // Milisegundos esperando a la GPU desde el principio (solo crece): el
    // componente Profiler resta la diferencia entre frames al tiempo del
    // frame para saber cuanto trabajo la CPU.
    double fenceWaitTotalMs() const { return fence_wait_total_ms_; }
    // Milisegundos de GPU medidos desde el principio, de todas las vistas
    // (Render Textures, ojos de la VR, segunda vista del editor; solo crece):
    // la diferencia entre dos momentos dividida por los frames es lo que
    // cuesta de verdad cada frame (gpuProfiler().totalMilliseconds() es la
    // media de una vista).
    double gpuTotalMs() const { return gpu_total_ms_; }
    FrameTimings takeFrameTimings() {
        FrameTimings t = frame_timings_;
        frame_timings_ = {};
        return t;
    }

    // Shaders de superficie del usuario (.crshader): SPIR-V de surface.vert y
    // surface.frag con su codigo (ver shaders::compile). Devuelve el id que se
    // pone en MaterialData::surface_shader (-1 si la pipeline no se pudo crear).
    std::int32_t createSurfaceShader(const std::vector<std::uint32_t>& vertex_spirv,
                                     const std::vector<std::uint32_t>& fragment_spirv, std::string* error = nullptr);
    // Cambia el codigo de uno ya creado (recarga en caliente al guardar el
    // .crshader): los materiales que lo usan lo ven en el frame siguiente.
    bool updateSurfaceShader(std::int32_t id, const std::vector<std::uint32_t>& vertex_spirv,
                             const std::vector<std::uint32_t>& fragment_spirv, std::string* error = nullptr);
    // Con la sombra de vertex() (surface_shadow.vert; vacio = la estandar) y
    // el dominio: `transparent` (domain transparent) se dibuja en la pasada
    // del vidrio con el layout del vidrio (lee la copia de la escena y su
    // profundidad); sus materiales van como transparentes (MaterialData).
    std::int32_t createSurfaceShader(const std::vector<std::uint32_t>& vertex_spirv,
                                     const std::vector<std::uint32_t>& fragment_spirv,
                                     const std::vector<std::uint32_t>& shadow_vertex_spirv, bool transparent,
                                     std::string* error = nullptr, SurfacePipelines* made = nullptr);
    bool updateSurfaceShader(std::int32_t id, const std::vector<std::uint32_t>& vertex_spirv,
                             const std::vector<std::uint32_t>& fragment_spirv,
                             const std::vector<std::uint32_t>& shadow_vertex_spirv, bool transparent,
                             std::string* error = nullptr, SurfacePipelines* made = nullptr);
    // Para crear sus pipelines en otro hilo y darselos hechos (`made`) a las dos de arriba.
    // Nulo en el modo compatible, que no tiene shaders de superficie propios.
    std::shared_ptr<SurfaceShaderBuilder> surfaceShaderBuilder() const { return surface_builder_; }
    // Nombre de depuracion de sus pipelines (el del .crshader: "crshader
    // Agua.crshader (G-buffer)"...), para RenderDoc y Nsight. Nada sin
    // VK_EXT_debug_utils (validacion o CRAMION_VK_DEBUG_NAMES=1).
    void nameSurfaceShader(std::int32_t id, const std::string& name);
    std::optional<PickResult> takePickResult();
    bool pickPending() const;

    // Gizmos y ayudas en 3D con prueba de profundidad (OverlayGeometry.h). Se
    // dibujan en el frame siguiente a la llamada; se sustituyen enteras.
    void setOverlayGeometry(OverlayGeometry geometry) { overlay_geometry_ = std::move(geometry); }
    const OverlayGeometry& overlayGeometry() const { return overlay_geometry_; }
    // Dibujo de depuracion de los scripts (Debug.drawLine...): como la de
    // arriba, pero tambien en la vista de juego (sin ayudas del editor) y en
    // CramionPlayer; no en las RenderTexture ni en las capturas. Se sustituye
    // entera; vacia = coste cero.
    void setDebugGeometry(OverlayGeometry geometry) { debug_geometry_ = std::move(geometry); }
    const OverlayGeometry& debugGeometry() const { return debug_geometry_; }

    // Particulas (ParticleGeometry.h): discos suaves sobre la imagen HDR,
    // con profundidad. Se dibujan en el frame siguiente; se sustituyen enteras.
    void setParticles(ParticleDrawList particles) { particles_ = std::move(particles); }
    // Zonas de fuego (fire::Fire): mapas de calor, quemado y humo de la
    // simulacion (hasta kFireZoneSlots). Vacio = sin fuego.
    void setFireZones(const std::vector<FireZone>& zones) {
        fire_pass_.setZones(zones);
        if (fireSimulated()) fire_volumes_.setZones(zones);
    }
    // Fuegos y humos simulados (fire::FireVolume) de este cuadro. Vacio = coste cero.
    void setFireVolumes(std::vector<FireVolumeDesc> volumes) {
        if (fireSimulated()) fire_volumes_.setVolumes(std::move(volumes));
    }
    // Calidad del fuego y el humo: -1 = segun el PC (Bajo 0, Medio 1, Alto 2, Ultra 3),
    // 0 = sin simular, el dibujo de siempre (FirePass), 1..3 = simulados, cada vez con mas
    // detalle y mas fuegos a la vez. El presupuesto adaptativo baja desde ahi.
    void setFireQuality(int level);
    int fireQuality() const { return fire_quality_; }
    // El de este cuadro se simula (en el modo compatible, nunca).
    bool fireSimulated() const { return fire_volumes_.ready() && post_.fire_simulated; }
    bool fireVolumesSupported() const { return fire_volumes_.ready(); }
    const FireVolumes::Stats& fireVolumeStats() const { return fire_volumes_.stats(); }
    // La luz que da la llama de uno (antes de setFireVolumes: es la del cuadro anterior).
    bool fireVolumeEmission(std::uint64_t id, FireVolumes::Emission& out) const { return fire_volumes_.emission(id, out); }
    // Copia de la rejilla de un fuego (pruebas): espera a la GPU.
    bool readFireVolume(std::uint64_t id, FireVolumes::Snapshot& out) const { return fire_volumes_.snapshot(id, out); }
    const ParticleDrawList& particles() const { return particles_; }
    // Sprites y tilemaps 2D (SpriteGeometry.h): cuadrados con textura sobre
    // la imagen HDR, en el orden dado. Se sustituyen enteros cada frame.
    void setSprites(SpriteDrawList sprites) { sprites_ = std::move(sprites); }
    const SpriteDrawList& sprites() const { return sprites_; }
    // Las imagenes de los sprites cambiaron en disco: volver a leerlas.
    void reloadSpriteTextures() { sprite_pass_.reloadTextures(); }
    // Memoria baja (CramionCore MemoryPressure.h): las texturas de los sprites
    // que no se dibujan y, en un aviso critico, la cache de pipelines (a
    // disco y vacia; VulkanDevice::trimPipelineCache).
    void trimSpriteTextures() { sprite_pass_.trimTextures(device_, !sprites_.empty()); }
    std::uint64_t trimPipelineCache() { return device_.trimPipelineCache(); }

    // Contorno de seleccion (naranja, como Unity) alrededor de estos actores
    // (indices en scene.actors()): mas intenso donde se ven, tenue donde algo
    // los tapa. Vacio = sin contorno (y sin coste).
    void setOutlinedActors(std::vector<std::uint32_t> actor_indices) {
        outlined_actors_ = std::move(actor_indices);
    }
    const std::vector<std::uint32_t>& outlinedActors() const { return outlined_actors_; }
    // Contornos de juego (componente Outline, RM-capas): estilos y actores
    // (indices en scene.actors()) de este frame. Funcionan en el juego
    // exportado y en la vista Juego, con mascara propia (silueta y parte
    // visible, como el Custom Depth/Stencil de UE5). Vacio = sin coste.
    void setGameOutlines(scene::GameOutlines outlines) { game_outlines_ = std::move(outlines); }
    const scene::GameOutlines& gameOutlines() const { return game_outlines_; }
    // Mascara reactiva tambien para DLSS (Bias Current Color Mask de NGX, la
    // misma que recibe FSR 3). CVar render.DlssReactiveMask (1 por defecto).
    void setDlssReactiveMask(bool enabled) { dlss_reactive_mask_ = enabled; }
    bool dlssReactiveMask() const { return dlss_reactive_mask_; }
    // Actores dibujados como viewmodel el ultimo frame (estadisticas y pruebas).
    std::uint32_t viewmodelDraws() const { return viewmodel_draws_; }
    // --- Capas de render del resto de cosas (RM2-capas) ---
    // Las particulas (ParticleDrawList::*_layers), los sprites
    // (SpriteQuad::layers), el VFX Graph (VfxInstanceDesc::layers), los
    // terrenos (TerrainDesc::render_layers, con su hierba), el agua
    // (WaterBodyDesc::render_layers) y los decals (Decal::layers) traen las
    // suyas; los bloques (con su agua) y la vegetacion, una para todos. Cada
    // vista los dibuja si comparten capa con su culling mask (la sonda de
    // reflexion, con la suya) y cada luz, su sombra si comparten capa con
    // sus shadow_layers. Por defecto, la capa 0.
    void setVoxelLayers(std::uint32_t layers) { voxel_layers_ = layers; }
    std::uint32_t voxelLayers() const { return voxel_layers_; }
    void setFoliageLayers(std::uint32_t layers) { foliage_layers_ = layers; }
    std::uint32_t foliageLayers() const { return foliage_layers_; }
    // La culling mask de la vista que se esta dibujando (la de la camara, la
    // de la Render Texture, la de la sonda...).
    std::uint32_t viewLayers() const { return view_layers_; }

    // Antialiasing de la imagen final.
    void setAntialiasingEnabled(bool enabled) { post_.fxaa = enabled; }
    bool antialiasingEnabled() const { return post_.fxaa; }

    void setBloomEnabled(bool enabled) { post_.bloom = enabled; }
    bool bloomEnabled() const { return post_.bloom; }

    void setSsaoEnabled(bool enabled) { post_.ambient_occlusion = enabled; }
    // Luz volumetrica: rayos de sol visibles en el polvo del aire al entrar
    // por ventanas y huecos. `density` en 1/m (0.01-0.05 es aire con polvo).
    void setVolumetricEnabled(bool enabled) { post_.volumetric_light = enabled; }
    bool volumetricEnabled() const { return post_.volumetric_light; }
    void setVolumetricDensity(float density) { post_.volumetric_density = density; }
    float volumetricDensity() const { return post_.volumetric_density; }
    bool ssaoEnabled() const { return post_.ambient_occlusion; }

    // Milisegundos de GPU de cada pasada (medias de ~1 s).
    const GpuProfiler& gpuProfiler() const { return gpu_profiler_; }

    // Reflejos de pantalla.
    void setSsrEnabled(bool enabled) { post_.reflections = enabled; }
    bool ssrEnabled() const { return post_.reflections; }

    // Trazado de rayos por hardware para la luz rebotada y los reflejos (si
    // la GPU lo tiene). Apagado, se usan los de pantalla con la sonda.
    // Cambia el coste del frame: el presupuesto adaptativo vuelve a medir
    // (si no, lo que ya habia bajado seguiria apagado hasta reiniciar).
    void setRayTracingEnabled(bool enabled) {
        if (enabled != rt_enabled_) budget_.reset();
        rt_enabled_ = enabled;
        // Las imagenes del trazado (sombras por rayos, path tracing) solo
        // ocupan memoria si se usan: otro tamano, destinos nuevos.
        if (rayTargetsKey() != rt_targets_key_) targets_dirty_ = true;
    }
    bool rayTracingEnabled() const { return rt_enabled_; }
    // Al terminar una carga (todo subido): la escena de rayos pendiente, ya,
    // sin esperar el segundo de calma. Si no, los primeros instantes de juego
    // iban sin rayos y se encendian de golpe (con su tiron) ya jugando.
    void flushPendingRayTracingScene() {
        if (rt_model_edit_pending_) rt_scene_dirty_ = true;
    }
    // Otra escena: la cache de radiancia de los rayos (luz rebotada guardada
    // en el mundo) era de la anterior. Rehacer la escena de rayos ya no la
    // vacia (en el mismo nivel sigue valiendo).
    void resetRayTracingCache() {
        ray_tracing_.resetCache();
        rt_scene_used_.clear();  // otra escena: los indices de modelo ya son otros
    }
    // Otra escena: los dos cubos de la sonda (y lo que ven, y con que luz) eran
    // de la anterior, y probeCaptureDue podia volver a uno de ellos. Como al
    // arrancar: solo cielo hasta la primera captura, que entra sin fundido.
    void resetReflectionProbe() {
        probe_ready_ = false;
        probe_face_ = -1;
        probe_finish_pending_ = false;
        probe_fade_ = 1.0f;
        probe_slow_seconds_ = 0.0f;
        probe_still_seconds_ = 0.0f;
        probe_lost_swap_valid_ = false;
        probe_capture_mixed_ = false;
        probe_capture_restarted_ = false;
        probe_last_capture_mixed_ = false;
        probe_trust_ = {1.0f, 1.0f};
        for (std::vector<float>& distances : probe_distances_) distances.clear();
        for (std::vector<float>& signature : probe_cube_signature_) signature.clear();
    }
    bool rayTracingSupported() const { return device_.rayTracingSupported(); }
    // Se esta trazando de verdad este frame (soportado, activado y listo).
    bool rayTracingActive() const {
        return rt_enabled_ && !simpleLighting() && device_.rayTracingSupported() && ray_tracing_.ready();  // UNLIT, PSX
    }
    // Hace falta la escena de rayos (trazado o path tracing pedidos). Si no,
    // no se construye nada: ni BLAS, ni TLAS, ni cache.
    // En el pipeline PSX, tampoco: la que hubiera se queda un rato sin
    // actualizar (updateActors), por si se vuelve al realista.
    bool rayTracingWanted() const {
        return !psx() && (rt_enabled_ || path_tracing_ || pathTracingRealtimeWanted()) && device_.rayTracingSupported();
    }

    // Path tracing (como el de Unreal): la imagen de referencia con luz
    // fisicamente correcta (path_trace.comp). Suma un camino por pixel y
    // frame mientras nada cambie; al mover la camara, una luz o un objeto
    // empieza de nuevo. Necesita trazado de rayos por hardware.
    void setPathTracingEnabled(bool enabled) {
        if (enabled != path_tracing_) path_tracing_reset_ = true;
        path_tracing_ = enabled;
        if (rayTargetsKey() != rt_targets_key_) targets_dirty_ = true;
    }
    bool pathTracingEnabled() const { return path_tracing_; }
    bool pathTracingActive() const {
        return path_tracing_ && !simpleLighting() && device_.rayTracingSupported() && ray_tracing_.ready();  // UNLIT, PSX
    }

    // Path tracing EN TIEMPO REAL, para jugar: la luz de cada pixel (sol,
    // cielo, luces, rebotes y reflejos) la calcula un camino por frame, con el
    // mismo codigo que la referencia de arriba, y DLSS Ray Reconstruction le
    // quita el ruido al escalar. No acumula: moverse no lo empieza de nuevo.
    // Necesita una GPU RTX, un controlador que lo tenga y nvngx_dlssd.dll junto
    // al .exe; si falta algo no hace nada y se queda la iluminacion de siempre
    // (el motivo, en pathTracingRealtimeStatus). La referencia manda si estan
    // las dos encendidas.
    void setPathTracingRealtimeEnabled(bool enabled);
    bool pathTracingRealtimeEnabled() const { return path_tracing_realtime_; }
    bool pathTracingRealtimeSupported() const {
        // (DLSS aun arrancando: se da por hecho; finishDlssStart lo corrige.)
        return device_.rayTracingSupported() && !device_.compatMode() && dlss_.rayReconstructionExpected();
    }
    bool pathTracingRealtimeWanted() const { return path_tracing_realtime_ && pathTracingRealtimeSupported(); }
    bool pathTracingRealtimeActive() const {
        return pathTracingRealtimeWanted() && rr_ready_ && !path_tracing_ && !simpleLighting() && ray_tracing_.ready();
    }
    std::string pathTracingRealtimeStatus() const;
    // Rebotes en tiempo real (aparte de los de la referencia): cada uno son dos
    // rayos mas por pixel.
    std::uint32_t pathTracingRealtimeBounces() const { return path_tracing_realtime_bounces_; }
    void setPathTracingRealtimeBounces(std::uint32_t bounces) {
        path_tracing_realtime_bounces_ = std::clamp(bounces, 1u, 8u);
    }
    // Caminos por pixel y frame en tiempo real: con mas, menos ruido en las
    // sombras y en movimiento; el coste de los rayos crece igual.
    std::uint32_t pathTracingRealtimeSamples() const { return path_tracing_realtime_samples_; }
    void setPathTracingRealtimeSamples(std::uint32_t samples) {
        path_tracing_realtime_samples_ = std::clamp(samples, 1u, 4u);
    }
    // Diametro del disco del sol en el path tracing (los dos modos), en grados:
    // el de verdad, 0.53; mas grande, sombras que se abren antes con la
    // distancia (luz de estudio, neblina).
    float pathTracingSunAngle() const { return path_tracing_sun_angle_; }
    void setPathTracingSunAngle(float degrees) {
        const float angle = std::clamp(degrees, 0.1f, 20.0f);
        if (angle != path_tracing_sun_angle_) path_tracing_reset_ = true;
        path_tracing_sun_angle_ = angle;
    }
    // Esta vista la pinta entera el path tracing (todo lo que no es cielo): el
    // SSAO, la GI, los reflejos y las sombras por rayos se sobrescribirian, asi
    // que no se calculan.
    // El aire tiene algo que dibujar (con la luz volumetrica encendida): la
    // niebla por altura, el polvo o algun volumen de niebla. No en las caras de
    // la sonda (la formula de siempre) ni en las iluminaciones sin aire (Unlit,
    // movil en Baja: solo ponen la formula).
    bool volumetricWanted() const {
        if (!post_.volumetric_light || capturing_ || unlitLightingNow() || psx() || mobile_level_ == 0) return false;
        if (post_.volumetric_density > 0.0f || post_.fog_density > 0.0f) return true;
        return std::any_of(fog_volumes_.begin(), fog_volumes_.end(), [](const FogVolume& v) { return v.density > 0.0f; });
    }
    // Esta vista lleva el volumen del aire (AirVolume.h: se crea al empezar el
    // frame siguiente a pedirlo; en el modo compatible no hay).
    bool volumetricActive() const { return air_volume_.ready() && volumetricWanted(); }
    // Y la niebla por altura va dentro de el (la formula, solo mas alla).
    bool fogInVolume() const { return volumetricActive() && post_.fog_density > 0.0f; }
    bool pathTraceReplacesLighting() const {
        return (pathTracingActive() || pathTracingRealtimeActive()) && !isolated() && !xr_view_frame_ &&
               drawModeNow() == SceneDrawMode::Lit;
    }
    // Esta vista la traza el path tracing en tiempo real.
    bool pathTracingRealtimeNow() const { return pathTracingRealtimeActive() && pathTraceReplacesLighting(); }
    // La GI de esta vista sale de los rayos (rt_gi.comp): ya trae la oclusion
    // del mundo, asi que el SSAO no se aplica encima (oscurecia dos veces las
    // esquinas y los interiores) ni se calcula.
    bool rayTracedGiActive() const {
        return post_.global_illumination && !bakedGiActive() && rayTracingActive() && !isolated() &&
               !pathTraceReplacesLighting();
    }
    // Caminos sumados por pixel hasta ahora y tope (al llegar deja de trazar).
    std::uint32_t pathTracingSamples() const { return path_tracing_samples_; }
    std::uint32_t pathTracingMaxSamples() const { return path_tracing_max_samples_; }
    void setPathTracingMaxSamples(std::uint32_t samples) {
        path_tracing_max_samples_ = std::max(samples, 1u);
    }
    // Rebotes de la luz (1 = solo luz directa y un rebote de cielo).
    std::uint32_t pathTracingBounces() const { return path_tracing_bounces_; }
    void setPathTracingBounces(std::uint32_t bounces) {
        if (bounces != path_tracing_bounces_) path_tracing_reset_ = true;
        path_tracing_bounces_ = std::clamp(bounces, 1u, 16u);
    }
    void resetPathTracing() { path_tracing_reset_ = true; }

    // Occlusion culling (Hi-Z) de los escenarios. Apagado queda el de campo
    // de vision, tambien en la GPU.
    void setOcclusionCullingEnabled(bool enabled) { occlusion_culling_enabled_ = enabled; }
    bool occlusionCullingEnabled() const { return occlusion_culling_enabled_; }

    // --- Geometria virtualizada (VulkanRendererVirtual.cpp, VirtualGeometry.h) ---
    // Las CVars render.virtual.Enabled (-1 = el ajuste grafico, 0 / 1) y
    // render.virtual.PixelError (0 = el ajuste grafico).
    void setVirtualGeometryOverrides(int enabled, float pixel_error);
    // La GPU la admite (mesh shaders) / ademas esta encendida.
    bool virtualGeometrySupported() const { return virtual_geometry_.created(); }
    bool virtualGeometryEnabled() const;
    struct VirtualGeometryStats {
        VirtualGeometry::Stats view;       // la vista principal, hace uno o dos frames
        std::uint32_t meshes = 0;          // jerarquias en la GPU
        std::uint64_t mesh_triangles = 0;  // los de sus mallas originales
        std::uint64_t mesh_bytes = 0;      // lo que ocupan las jerarquias
        std::uint64_t source_bytes = 0;    // y los vertices e indices originales
        std::size_t pending = 0;           // por construir o subir
    };
    VirtualGeometryStats virtualGeometryStats() const;

    // Mapa de entorno HDR (el cielo fotografiado de la escena, p. ej. el de
    // Bistro). Sustituye al cielo fisico en el fondo, la niebla, el IBL y los
    // rayos. false si no se pudo leer.
    bool loadEnvironment(const std::filesystem::path& path);
    void setEnvironmentEnabled(bool enabled) { environment_enabled_ = enabled; }
    bool environmentEnabled() const { return environment_enabled_; }
    bool environmentLoaded() const { return environment_.loaded(); }
    bool environmentActive() const { return environment_enabled_ && environment_.loaded(); }
    // Hacia el sol de la foto (para colocar ahi la luz direccional).
    const core::Vec3& environmentSunDirection() const { return environment_.sunDirection(); }

    // Lluvia reciente: superficies a la intemperie mojadas (`wetness`, 0..1)
    // y charcos (`puddles`, 0..1) con las ondas de las gotas. 0 = seco.
    void setWeather(float wetness, float puddles) {
        wetness_ = wetness;
        puddles_ = puddles;
    }
    void setRainEnabled(bool enabled) { rain_enabled_ = enabled; }
    bool rainEnabled() const { return rain_enabled_; }
    // Sistema de ambiente (PrecipitationPass.h): lluvia, nieve y polvo que
    // caen, nieve acumulada, tinte de la estacion, destello y trazo de los
    // rayos y niebla del horizonte. Por defecto, nada.
    void setPrecipitation(PrecipitationSettings settings) { precipitation_ = std::move(settings); }
    const PrecipitationSettings& precipitation() const { return precipitation_; }
    std::uint32_t precipitationParticles() const { return precipitation_pass_.lastCount(); }
    bool rainAvailable() const { return wetness_ > 0.0f || puddles_ > 0.0f; }

    // Zona inundada: una lamina de agua sobre el suelo (como los charcos, pero
    // grande), en una elipse de radios `radii` (x, z) centrada en `center`
    // (x, z) con la orilla irregular. Radios 0 = sin agua.
    void setWater(const core::Vec2& center, const core::Vec2& radii) {
        water_center_ = center;
        water_radii_ = radii;
    }
    void setWaterEnabled(bool enabled) { water_enabled_ = enabled; }
    bool waterEnabled() const { return water_enabled_; }
    bool waterAvailable() const { return water_radii_.x > 0.0f && water_radii_.y > 0.0f; }

    // Decals: estampas (textura o color), charcos locales y manchas de
    // humedad proyectados sobre lo que haya dentro de su caja, como los
    // Decal Actors de Unreal. Los charcos se suman a los de la lluvia global.
    // Hasta kMaxDecals que toquen la vista por frame (el resto se ignora).
    struct Decal {
        core::Mat4 world_to_decal = core::Mat4::identity();  // mundo -> caja [-0.5, 0.5]^3
        core::Vec3 axis{0.0f, 1.0f, 0.0f};  // eje Y de la caja en el mundo (se proyecta a lo largo)
        core::Vec3 color{1.0f, 1.0f, 1.0f};
        float opacity = 1.0f;
        int type = 0;         // 0 estampa, 1 charco, 2 humedad
        int texture = -1;     // ranura de loadDecalTexture (-1 = sin textura)
        float edge_softness = 0.1f;
        float angle_fade = 0.2f;  // coseno minimo entre la superficie y el eje
        float roughness = 0.5f;
        float roughness_amount = 0.0f;
        float metallic = 0.0f;
        float amount = 1.0f;  // charco: nivel del agua; humedad: cuanto moja
        // Canales opcionales de la estampa (ranuras de loadDecalTexture, -1 = ninguno).
        int normal_texture = -1;
        float normal_strength = 1.0f;  // negativa: verde invertido (DirectX)
        int orm_texture = -1;          // r oclusion, g rugosidad, b metalicidad
        int emission_texture = -1;     // sin ella, emite el color de la estampa
        core::Vec3 emission{};         // HDR lineal (color x intensidad; 0 = sin emision)
        // Capas de render (RM2-capas; Decal.render_layers): las vistas con alguna
        // en su culling mask lo dibujan. Por defecto la 0.
        std::uint32_t layers = 1u;
    };
    void setDecals(std::vector<Decal> decals) { decals_ = std::move(decals); }
    const std::vector<Decal>& decals() const { return decals_; }
    // Carga una imagen (PNG, JPG, TGA...) para los decals (color, normal, ORM
    // o emision) y devuelve su ranura (0..kMaxDecalTextures-1); la misma ruta
    // devuelve la misma ranura. -1 si no se pudo leer o no quedan ranuras. Se
    // lee en otro hilo y acaba en una capa del atlas de decals.
    int loadDecalTexture(const std::filesystem::path& file);

    // Nubes volumetricas.
    void setCloudsEnabled(bool enabled) { clouds_enabled_ = enabled; }
    void setCloudSettings(const CloudSettings& settings) { cloud_settings_ = settings; }
    // Color del cielo fisico o degradado (componente Sky).
    void setSkyColors(const SkyColorSettings& settings) { sky_colors_ = settings; }
    // Tinte LINEAL del disco del sol, encima del del Sky (1 = sin cambio): el
    // sol fisico (Luz fisica del post-procesado, scene/Atmosphere.h) lo pone
    // del color y el brillo de la luz que llega al suelo.
    void setSunDiskTint(const core::Vec3& tint) { sun_disk_tint_ = tint; }
    const SkyColorSettings& skyColors() const { return sky_colors_; }
    bool cloudsEnabled() const { return clouds_enabled_; }
    // Tope de calidad propio del renderizador (el movil en Baja y Media): con
    // false no hay nubes aunque la escena las pida. setCloudsEnabled lo llama
    // la escena en cada frame (RenderSync, componente Sky) y no puede pisarlo.
    void setCloudsAllowed(bool allowed) { clouds_allowed_ = allowed; }
    bool cloudsAllowed() const { return clouds_allowed_; }

    // Sonda de reflexion de la escena (si no, lo que el SSR no ve refleja el
    // cielo).
    void setReflectionProbeEnabled(bool enabled) {
        // Modo compatible: sin sonda (cada cara es otro frame entero y su
        // iluminacion solo lee una).
        if (device_.compatMode()) enabled = false;
        if (enabled != probe_enabled_) budget_.reset();
        probe_enabled_ = enabled;
    }
    bool reflectionProbeEnabled() const { return probe_enabled_; }
    // Coste de la sonda (CVars render.probe.*). Cada cara es casi otro frame
    // entero, asi que en una GPU floja o con un mundo grande se limita cada
    // cuanto se captura y hasta donde se dibuja. 0 = automatico segun el
    // nivel de la GPU (Bajo / Medio / Alto / Ultra).
    struct ReflectionProbeLimits {
        std::uint32_t face_interval = 0;  // frames entre una cara y la siguiente
        float min_seconds = 0.0f;         // segundos minimos entre capturas completas
        float draw_distance = 0.0f;       // metros: lo mas lejano queda como cielo
        bool terrain = true;              // false: el terreno no entra en la captura
    };
    void setReflectionProbeLimits(const ReflectionProbeLimits& limits) { probe_limits_ = limits; }
    const ReflectionProbeLimits& reflectionProbeLimits() const { return probe_limits_; }

    // --- Sondas de reflexion colocadas (ReflectionProbeSet.h; el codigo en
    // VulkanRendererReflectionProbes.cpp) ---
    // Las de la escena, cada frame (RenderSync, componente ReflectionProbeBox).
    void setPlacedReflectionProbes(std::vector<PlacedReflectionProbe> probes) { placed_probes_ = std::move(probes); }
    const std::vector<PlacedReflectionProbe>& placedReflectionProbes() const { return placed_probes_; }
    // CVar render.probe.Placed (apagada: los reflejos de siempre, solo la
    // sonda que sigue a la camara).
    void setPlacedProbesEnabled(bool enabled) { placed_probes_enabled_ = enabled; }
    bool placedProbesEnabled() const { return placed_probes_enabled_; }
    // La GPU puede: fuera del modo compatible con imageCubeArray (mezcla de 2
    // por pixel) y en el modo compatible con una sola por frame (la que manda
    // donde esta la camara, en el hueco de la sonda de la camara).
    bool placedProbesSupported() const {
        return reflection_probe_.placedSupported() || reflection_probe_.singleSupported();
    }
    // Los cubos horneados (el .crrefl de la escena): sustituyen a los que
    // hubiera (como mucho kMaxPlacedProbeCubes). Espera a la GPU: al abrir la
    // escena o tras hornear. Vacio: ninguna sonda colocada se usa.
    void setBakedReflectionCubes(std::vector<BakedReflectionCube> cubes);
    const std::vector<BakedReflectionCube>& bakedReflectionCubes() const { return placed_cubes_; }
    // Hornea un cubo desde `position` con la escena tal como se ve ahora: las
    // seis caras (como la sonda de la camara), el prefiltrado por rugosidad y
    // la lectura a la CPU. Espera a la GPU; entre frames (no en medio de uno).
    // Con el trazado de rayos encendido se hornea con la rasterizacion (el
    // trazado se apaga solo durante el horneado y vuelve igual). false con el
    // motivo si no se puede (modo compatible, sin un frame dibujado antes).
    // `culling_mask` (RM2-capas, ReflectionProbeBox.culling_mask): las capas que
    // ve la sonda (todas por defecto; con otras que la camara, el escenario se
    // dibuja por la CPU en las seis caras).
    bool bakeReflectionCube(const scene::Scene& scene, const core::Vec3& position, BakedReflectionCube& out,
                            std::string* error = nullptr, std::uint32_t culling_mask = scene::kAllRenderLayers);
    // Cuantas sondas colocadas leyo la iluminacion en el ultimo frame de pantalla.
    std::uint32_t activePlacedProbes() const { return placed_active_count_; }

    // GTAO (gtao.frag, CVar render.ao.Gtao) en lugar del SSAO de siempre, con
    // normales dobladas y oclusion especular. Solo con el SSAO encendido,
    // desde el nivel Medio (gtaoActive); en gama baja sigue el SSAO. En el
    // modo compatible, una version ligera (1 corte, sin normal doblada) que
    // se lee como el SSAO. Con GI por rayos no hay ninguno de los dos.
    void setGtaoEnabled(bool enabled) { gtao_requested_ = enabled; }
    // Oclusion de contacto con la GI por rayos (gtao.frag de radio corto): la luz
    // rebotada va a media resolucion y con filtro, y se pierde lo que oscurece el
    // borde de los pies en el suelo, las grietas y las juntas. `amount` 0 = sin ella.
    void setContactOcclusion(float amount, float radius) {
        contact_ao_ = std::clamp(amount, 0.0f, 1.0f);
        contact_ao_radius_ = std::clamp(radius, 0.05f, 1.0f);
    }
    bool contactOcclusionNow() const;
    bool gtaoEnabled() const { return gtao_requested_; }
    bool gtaoActive() const;
    // Oclusion del cielo vista desde arriba (sin trazado de rayos): el
    // sotobosque y lo que esta bajo tejados no reciben todo el cielo aunque lo
    // que los tapa no salga en pantalla.
    void setSkyOcclusionEnabled(bool enabled) { sky_occlusion_enabled_ = enabled && !device_.compatMode(); }
    bool skyOcclusionEnabled() const { return sky_occlusion_enabled_; }

    // Iluminacion global de pantalla (luz rebotada).
    void setGiEnabled(bool enabled) { post_.global_illumination = enabled; }
    bool giEnabled() const { return post_.global_illumination; }

    // Tonemapper: false = Khronos PBR Neutral (colores fieles), true = ACES.
    void setAcesTonemapper(bool aces) {
        post_.tonemapper = aces ? Tonemapper::Aces : Tonemapper::Neutral;
    }
    bool acesTonemapper() const { return post_.tonemapper == Tonemapper::Aces; }

    void setLightShaftsEnabled(bool enabled) { post_.light_shafts = enabled; }
    bool lightShaftsEnabled() const { return post_.light_shafts; }

    // --- Exposicion (como el "Exposure" de un Post Process Volume) ---
    void setAutoExposureEnabled(bool enabled) { post_.auto_exposure = enabled; }
    bool autoExposureEnabled() const { return post_.auto_exposure; }

    // Compensacion en EV: +1 = el doble de brillo, -1 = la mitad.
    void setExposureCompensation(float ev) { post_.exposure_compensation = ev; }
    float exposureCompensation() const { return post_.exposure_compensation; }

    // Exposicion aplicada y luminancia media medida (leidas de la GPU con un
    // par de frames de retraso; solo para mostrarlas).
    float currentExposure() const { return displayed_exposure_; }
    float measuredLuminance() const { return displayed_luminance_; }

    bool isInitialized() const { return initialized_; }

    // --- Integracion con herramientas (CramionEditor) ---
    // Lo que necesita una UI dibujada con Vulkan (Dear ImGui) para compartir
    // el dispositivo y la swapchain del renderizador.
    struct NativeHandles {
        VkInstance instance = VK_NULL_HANDLE;
        VkPhysicalDevice physical_device = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        std::uint32_t queue_family = 0;
        VkQueue queue = VK_NULL_HANDLE;
        VkFormat swapchain_format = VK_FORMAT_UNDEFINED;
        std::uint32_t image_count = 0;
        std::uint32_t api_version = 0;
    };
    NativeHandles nativeHandles() const;

    // Se llama cada frame dentro del ultimo pase (sobre la imagen de la
    // swapchain, ya con el FXAA): lo que se dibuje ahi queda encima de todo.
    using OverlayCallback = std::function<void(VkCommandBuffer)>;
    void setOverlayCallback(OverlayCallback callback) { overlay_ = std::move(callback); }

    // La imagen final de la escena (tono y gamma aplicados, antes del FXAA),
    // legible como textura (SHADER_READ_ONLY_OPTIMAL) durante el overlay.
    // Cambia al redimensionar: sceneImageGeneration() avisa de ello.
    VkImageView sceneImageView() const { return static_cast<VkImageView>(*ldr_color_.view()); }
    // Copia a la CPU la ultima imagen terminada (la de sceneImageView(): con
    // tono y gamma, RGBA8). Espera a la GPU: para pruebas y capturas.
    bool readSceneImage(asset::ImageRgba8& image);

    // --- Terrenos (TerrainPass.h) ---
    // Mapa de alturas `resolution` x `resolution` (0..1) y pesos de las capas
    // `splat_resolution`^2 (dos RGBA8). Devuelve un identificador (0 = error).
    std::uint32_t createTerrain(std::uint32_t resolution, std::uint32_t splat_resolution);
    // Streaming sin tirones (ver TerrainPass): prepareTerrainAsync desde un
    // hilo de trabajo (crea las imagenes y envia su copia sin esperar);
    // en el principal, cuando preparedTerrainReady, adoptTerrain (O(1); 0 =
    // reintentar en otro frame). nullptr = no se pudo preparar.
    std::shared_ptr<PreparedTerrain> prepareTerrainAsync(const TerrainPixels& pixels) const {
        return terrain_pass_.prepareTerrainAsync(pixels);
    }
    bool preparedTerrainReady(const std::shared_ptr<PreparedTerrain>& prepared) const {
        return TerrainPass::preparedTerrainReady(prepared);
    }
    std::uint32_t adoptTerrain(const std::shared_ptr<PreparedTerrain>& prepared);
    // Tope de bytes por frame de las subidas del terreno (0 = sin tope).
    // CVar stream.UploadMBPerFrame.
    void setTerrainUploadBudget(std::size_t bytes_per_frame) { terrain_pass_.setUploadBudget(bytes_per_frame); }
    std::size_t terrainUploadBytes() const { return terrain_pass_.lastUploadBytes(); }
    std::size_t terrainPendingUploadBytes() const { return terrain_pass_.pendingUploadBytes(); }
    // Bloques de hierba compartidos por las teselas cercanas (0 = uno por
    // tesela). CVar render.terrain.GrassPool.
    void setGrassPoolSize(std::uint32_t blocks) { terrain_pass_.setGrassPoolSize(blocks); }
    // Texturas de las capas leidas en segundo plano. CVar render.terrain.AsyncLayers.
    void setTerrainAsyncLayers(bool async) { terrain_pass_.setAsyncLayers(async); }
    // Calidad del suelo sin repeticion (-1 = la del hardware). CVar render.terrain.GroundQuality.
    void setTerrainGroundQuality(int quality) { terrain_pass_.setGroundQuality(quality); }
    // Malla y color del terreno de la escena de rayos calculados en segundo
    // plano (la escena se rehace cuando estan). CVar render.rt.AsyncTerrain.
    void setRayTracingAsyncTerrain(bool async) { rt_async_terrain_ = async; }
    // TAA (CVars render.taa.*): peso maximo del frame nuevo (0,12 = como
    // siempre; mas = mas nitido y menos suave), el que toma donde la mascara
    // reactiva esta llena (transparentes encima: VFX, particulas, sprites,
    // lluvia, .crshader transparentes) y la fuerza de esa mascara (0 = sin
    // ella; tambien la de FSR 3). Cada frame, sin coste.
    void setTaaTuning(float frame_weight, float reactive_weight, float reactive_strength) {
        taa_frame_weight_ = std::clamp(frame_weight, 0.02f, 0.5f);
        taa_reactive_weight_ = std::clamp(reactive_weight, 0.0f, 1.0f);
        taa_reactive_strength_ = std::clamp(reactive_strength, 0.0f, 4.0f);
    }
    // Quien ejecuta las tareas en segundo plano de CramionFX (el sistema de
    // jobs de CramionCore). Sin el, un hilo propio. Al arrancar.
    void setTaskScheduler(TaskScheduler scheduler) { device_.setTaskScheduler(std::move(scheduler)); }
    // Envios a la GPU sin esperar aun en vuelo (estadisticas).
    std::size_t gpuAsyncInFlight() const { return device_.asyncInFlight(); }
    void destroyTerrain(std::uint32_t id);
    void setTerrainDesc(std::uint32_t id, const TerrainDesc& desc) { terrain_pass_.setDesc(id, desc); }
    // Una imagen de capa de terreno cambio en disco (ruta absoluta): sus terrenos la releen.
    int reloadTerrainLayerFile(const std::filesystem::path& file) { return terrain_pass_.reloadLayerFile(file); }
    // Lo que aparta la hierba: xyz = centro, w = radio (hasta 32). Tambien
    // aparta las plantas de los voxeles (VoxelPass::setInteractors).
    void setGrassInteractors(const std::vector<core::Vec4>& spheres) {
        terrain_pass_.setGrassInteractors(spheres);
        voxel_pass_.setInteractors(VoxelPass::kInteractorsScene, spheres);
    }
    // El agua de la escena: la hierba y sus plantas crecen distinto en la orilla.
    void setGrassWater(std::vector<GrassWater> water) { terrain_pass_.setGrassWater(std::move(water)); }
    // Agua (oceano, lagos, rios): los cuerpos de este frame y el reloj de sus olas.
    void setWaterBodies(const std::vector<WaterBodyDesc>& bodies, float time, int underwater = -1) {
        water_pass_.setBodies(bodies, time, underwater);
    }
    // Lo que rodea al agua cerca de la camara: su nivel, el suelo, lo que la
    // mueve y las olas de orilla (WaterField.h).
    void setWaterField(WaterFieldDesc desc) { water_pass_.setField(std::move(desc)); }
    // Espectro del oceano FFT (o el de una brisa, para el rizado de lagos y
    // rios, si no hay oceano; modes = nullptr: no hay agua).
    void setWaterSpectrum(const WaterSpectrumDesc& spectrum) { water_pass_.setSpectrum(spectrum); }
    // Una region de los datos completos (se sube en el siguiente frame).
    void updateTerrainHeights(std::uint32_t id, const float* heights, std::uint32_t x, std::uint32_t y,
                              std::uint32_t w, std::uint32_t h);
    void updateTerrainSplat(std::uint32_t id, const std::uint8_t* splat0, const std::uint8_t* splat1, std::uint32_t x,
                            std::uint32_t y, std::uint32_t w, std::uint32_t h) {
        terrain_pass_.updateSplat(id, splat0, splat1, x, y, w, h);
    }
    // Agujeros (mascara resolution^2, 255 = agujero; nullptr = ya no hay).
    void updateTerrainHoles(std::uint32_t id, const std::uint8_t* holes, std::uint32_t x, std::uint32_t y,
                            std::uint32_t w, std::uint32_t h) {
        terrain_pass_.updateHoles(id, holes, x, y, w, h);
        // Las sombras cacheadas (sol y luces locales) ya no valen: tapar el
        // ultimo agujero no sube nada (recordUploads no lo avisaria).
        staticGeometryChanged();
    }
    std::uint32_t terrainChunkCount() const { return terrain_pass_.chunkCount(); }

    // --- Voxeles (VoxelPass.h): mundos de bloques ---
    void setVoxelTextures(std::uint32_t size, const std::vector<VoxelTextureLayer>& layers) {
        voxel_pass_.setTextures(size, layers);
        staticGeometryChanged();
    }
    bool hasVoxelTextures() const { return voxel_pass_.hasTextures(); }
    void setVoxelSection(std::uint64_t key, const core::Vec3& origin, const std::uint32_t* vertices,
                         std::uint32_t vertex_count) {
        voxel_pass_.setSection(key, origin, vertices, vertex_count);
    }
    void removeVoxelSection(std::uint64_t key) {
        voxel_pass_.removeSection(key);
        staticGeometryChanged();
    }
    void clearVoxelSections() {
        voxel_pass_.clearSections();
        staticGeometryChanged();
        // Otro mundo (u otra dimension): el mapa de lluvia de los bloques de
        // antes ya no vale; se rehace en cuanto entren las secciones nuevas.
        rain_map_ready_ = false;
        rain_map_voxels_dirty_ = true;
    }
    void setVoxelTime(float seconds) { voxel_pass_.setTime(seconds); }
    // Lo que se mueve por el mundo de bloques (Voxel.moveBox, Voxel.pushFoliage):
    // aparta plantas y hojas a ras de suelo. xyz = pies, w = radio.
    void setVoxelInteractors(const std::vector<core::Vec4>& spheres) {
        voxel_pass_.setInteractors(VoxelPass::kInteractorsVoxels, spheres);
    }
    // Estilo de color liso (VoxelWorld::flat_colors): variacion de color por bloque.
    void setVoxelFlatColors(bool flat) { voxel_pass_.setFlatColors(flat); }
    void setVoxelsVisible(bool visible) { voxel_pass_.setVisible(visible); }
    VoxelStats voxelStats() const { return voxel_pass_.stats(); }
    // Plantas de los bloques (hierba, flores: cruces con recorte) solo hasta
    // esta distancia (m); 0 = todas (CVar voxel.PlantDistance).
    void setVoxelPlantDistance(float meters) { voxel_pass_.setPlantDistance(meters); }
    // TESELADO: relieve teselado de los bloques cercanos (VoxelPass::setTessellation; CVars voxel.tess.*). Se
    // aplica en el frame (apagado en el perfil movil y sin tessellationShader).
    void setVoxelTessellation(bool enabled, float distance, float depth, float density) {
        voxel_tess_enabled_ = enabled;
        voxel_tess_distance_ = distance;
        voxel_tess_depth_ = depth;
        voxel_tess_density_ = density;
    }
    bool voxelTessellationSupported() const { return voxel_pass_.tessellationSupported(); }
    bool hasVoxelSections() const { return !voxel_pass_.empty(); }
    // Personajes que apartan las plantas en el ultimo frame (pruebas).
    std::uint32_t voxelInteractorCount() const { return voxel_pass_.interactorCount(); }
    // Agua de bloques: sus caras por seccion (formato de water_voxel.vert; se
    // dibujan en el pase del agua) y su aspecto (un GpuWaterBody de tipo 3;
    // camera_inside = la camara esta en un bloque de agua: bajo el agua).
    void setVoxelWaterSection(std::uint64_t key, const core::Vec3& origin, const std::uint32_t* vertices,
                              std::uint32_t vertex_count) {
        voxel_pass_.setWaterSection(key, origin, vertices, vertex_count);
    }
    void removeVoxelWaterSection(std::uint64_t key) { voxel_pass_.removeWaterSection(key); }
    // Terreno lejano de los voxeles (VoxelPass::setFarSection, estilo Distant
    // Horizons): no toca las sombras cacheadas ni el mapa de lluvia.
    void setVoxelFarSection(std::uint64_t key, const core::Vec3& origin, float scale, const std::uint32_t* vertices,
                            std::uint32_t vertex_count) {
        voxel_pass_.setFarSection(key, origin, scale, vertices, vertex_count);
    }
    void removeVoxelFarSection(std::uint64_t key) { voxel_pass_.removeFarSection(key); }
    void setVoxelFarHole(const core::Vec3& center, float radius, float fade_end = 0.0f) {
        voxel_pass_.setFarHole(center, radius, fade_end);
    }
    void setVoxelWater(const GpuWaterBody& look, bool enabled, bool camera_inside) {
        water_pass_.setVoxelWater(look, enabled, camera_inside);
    }

    // --- Vegetacion instanciada (FoliagePass.h): millones de arboles ---
    // Sin parar la GPU (los buffers de antes se retiran unos frames).
    void setFoliage(const std::vector<FoliageInstance>& instances) {
        foliage_pass_.setInstances(instances);
        terrain_pass_.setGrassTrees(std::make_shared<const std::vector<FoliageInstance>>(instances));
        staticGeometryChanged();
    }
    // Lo mismo en segundo plano: los buffers se crean y suben en otra tarea
    // (submitAsync) y se cambian por los de antes cuando la GPU los tiene
    // (unos frames despues). Las instancias se comparten, sin copiar.
    void setFoliageAsync(std::shared_ptr<const std::vector<FoliageInstance>> instances) {
        terrain_pass_.setGrassTrees(instances);
        foliage_pass_.setInstancesAsync(std::move(instances));
    }
    void clearFoliage() {
        if (!foliage_pass_.empty() || foliage_pass_.asyncPending()) {
            foliage_pass_.clear();
            terrain_pass_.setGrassTrees(nullptr);
            staticGeometryChanged();
        }
    }
    void setFoliageSettings(const FoliageSettings& settings) {
        foliage_settings_wanted_ = settings;
        applyFoliageShadowOptions();
    }
    // Sombra de los arboles a gusto del jugador (Graphics.set "foliage_shadows"
    // y "foliage_shadow_lod"), encima de lo de cada Foliage. false = ningun
    // arbol hace sombra del sol. lod: 0 = hasta el shadow_distance de la
    // vegetacion (lo de siempre: los cercanos con todo el detalle, el resto con
    // la malla media); 1 = tambien los de detalle medio, hasta lod2_distance;
    // 2 = todos, hasta max_distance. Nunca mas alla del alcance de las sombras
    // del sol (Graphics.set("shadow_distance"); por defecto 100 m en PC) con
    // un 40 % de margen (scene/FoliageShadow.h): mas lejos no se ve sombra y
    // dibujar esos arboles en cada cascada costaba decenas de ms.
    void setFoliageShadowOptions(bool enabled, int lod) {
        foliage_shadows_ = enabled;
        foliage_shadow_lod_ = std::clamp(lod, 0, 2);
        applyFoliageShadowOptions();
    }
    bool foliageShadowsEnabled() const { return foliage_shadows_; }
    int foliageShadowLod() const { return foliage_shadow_lod_; }
    // La sombra de la hierba (Graphics.set("grass_shadows"), TerrainPass::setGrassShadows).
    void setGrassShadowsEnabled(bool enabled) { terrain_pass_.setGrassShadows(enabled); }
    bool grassShadowsEnabled() const { return terrain_pass_.grassShadows(); }
    // Las especies de toda la escena, hasta FoliagePass::kSpecies (la de cada arbol es su
    // sitio en la lista: FoliageInstance::species).
    void setFoliageSpecies(const std::vector<asset::TreeSpecies>& species) { foliage_pass_.setSpecies(species); }
    // Las especies que se dibujan ahora (las pendientes aun no cuentan).
    const std::vector<asset::TreeSpecies>& foliageSpecies() const { return foliage_pass_.species(); }
    // Los arboles lejanos con su impostor (FoliageImpostors) en vez de su malla.
    void setFoliageImpostors(bool on) { foliage_pass_.setImpostors(on); }
    // Origen del mundo (origen flotante): las instancias van en coordenadas absolutas.
    void setFoliageOrigin(const core::Vec3& origin) { foliage_pass_.setOrigin(origin); }
    const FoliageSettings& foliageSettings() const { return foliage_pass_.settings(); }
    FoliageStats foliageStats() const { return foliage_pass_.stats(); }

    // --- Liquidos (FluidPass.h): simulacion PBF en la GPU y superficie en
    // pantalla. CramionCore (fluid::FluidSystem) le da cada frame los ajustes,
    // las formas, las particulas nuevas y los subpasos.
    FluidPass& fluid() { return fluid_pass_; }
    // --- VFX Graph (VfxPass.h): particulas en la GPU. CramionCore
    // (vfx::VfxSystem) le da cada frame los efectos vivos y sus bloques.
    VfxPass& vfx() { return vfx_pass_; }
    const VfxPass& vfx() const { return vfx_pass_; }
    // --- Iluminacion horneada (BakedGi.h): volumenes de sondas. En modo
    // Baked sustituyen al SSGI / trazado de rayos (y funcionan sin ellos). ---
    void setBakedLighting(BakedLighting data);
    const BakedLighting& bakedLighting() const { return baked_; }
    void setLightingMode(LightingMode mode) { lighting_mode_ = mode; }
    LightingMode lightingMode() const { return lighting_mode_; }
    bool bakedGiActive() const;
    // El sol del horneado (modo Horneado) sigue valiendo: en modo horneado y
    // con la hora del dia sin moverlo. Entonces su luz directa ya esta en la GI.
    bool bakedSunActive(const core::Vec3& sun_direction) const;
    // --- Lightmaps (.crbake v4, PLAN-LIGHTMAPS Fase 2; VulkanRendererLightmaps.cpp) ---
    // Hay paginas subidas y el modo de iluminacion es Horneada.
    bool lightmapsActive() const;
    // Sube con cada setBakedLighting (RenderSync rehace su indice de registros).
    std::uint64_t bakedGeneration() const { return baked_generation_; }
    // El Light direccional esta en modo Horneada (lo pone RenderSync): con un
    // .crbake v4 y el sol donde estaba, sus sombras salen del lightmap.
    void setSunBakeMode(bool baked) { sun_bake_mode_ = baked; }
    bool sunBakeMode() const { return sun_bake_mode_; }
    // De donde salen las sombras del sol con la iluminacion de ahora.
    SunShadowSource sunShadowSource(const core::Vec3& sun_direction) const;
    // Los 9 coeficientes de la irradiancia del cielo (ya / pi), como los usa
    // lighting.frag: el cielo del horneado. Espera a la GPU (solo al hornear).
    std::array<core::Vec3, 9> readSkyIrradianceSh();
    // Exposicion manual fija (multiplica la de la hora del dia; <= 0 = la de
    // siempre): comparar capturas en tiempo real y horneada (MCP).
    void setExposureOverride(float exposure) { exposure_override_ = exposure; }
    float exposureOverride() const { return exposure_override_; }
    // "SSAO sobre lo horneado" (0..1; Fase 3): cuanto oscurece el SSAO la luz
    // de los lightmaps.
    void setLightmapAo(float amount) { lightmap_ao_ = std::clamp(amount, 0.0f, 1.0f); }
    float lightmapAo() const { return lightmap_ao_; }
    const LightmapAtlas& lightmapAtlas() const { return lightmap_atlas_; }
    const FluidPass& fluid() const { return fluid_pass_; }

    // --- Texturas de la interfaz (iconos, miniaturas del editor) ---
    // RGBA8 con mipmaps (se ven bien pequenas). Devuelve un identificador
    // (0 = error); su vista se registra en ImGui. destroyUiTexture espera a
    // la GPU: quitar varias de golpe, no una por frame.
    std::uint32_t createUiTexture(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height);
    // Lo mismo con una imagen ya comprimida (BC1-BC7 con sus mips, la de la
    // cache de texturas): se sube tal cual. 0 si no se pudo (o si la GPU no
    // lee BC: quien llama la sube en RGBA8).
    std::uint32_t createUiTextureCompressed(const asset::TextureData& texture);
    VkImageView uiTextureView(std::uint32_t id) const;
    void destroyUiTextures(const std::vector<std::uint32_t>& ids);

    // --- Vistas del editor (Escena y Juego) ---
    // Cada frame se dibuja con la camara de la escena y, al terminar, se copia
    // a la imagen de la vista `slot` (la que muestra el editor). Las demas
    // vistas conservan su ultimo frame. Cambian con el tamano, como la
    // imagen de la escena (sceneImageGeneration).
    static constexpr std::uint32_t kViewSlots = 2;
    void setViewSlot(std::uint32_t slot) { view_slot_ = slot < kViewSlots ? slot : 0; }
    // Modo de dibujo de la vista Escena (solo con las ayudas del editor).
    void setSceneDrawMode(SceneDrawMode mode) { scene_draw_mode_ = mode; }
    SceneDrawMode sceneDrawMode() const { return scene_draw_mode_; }
    bool wireframeSupported() const { return device_.fillModeNonSolidSupported(); }

    // --- Realidad virtual (OpenXR) ---
    // Con EngineInfo::enable_xr y un casco conectado. xr().beginFrame() al
    // empezar el frame (antes de la logica); luego renderXrStereo() con las
    // camaras de los dos ojos (o clearXrEye() si no hay) y xr().endFrame().
    xr::XrSystem& xr() { return xr_; }
    const xr::XrSystem& xr() const { return xr_; }
    bool xrAvailable() const { return xr_.available(); }
    // Conectar el casco con Vulkan ya creado (Play en VR sin reabrir):
    // xr().createInstance(...) primero (puede ir en otro hilo; tarda si
    // SteamVR arranca), luego connectXrSession() en el hilo del render. Falla
    // si el casco pide una GPU o extensiones que este Vulkan no tiene (hay que
    // crearlo con EngineInfo::enable_xr): `needs_restart` lo dice.
    bool connectXrSession(std::string* error, bool* needs_restart = nullptr);
    // Suelta el casco (espera a la GPU y cierra la sesion de VR).
    void stopXr();
    const std::string& xrAppName() const { return xr_app_name_; }
    int xrRuntimeChoice() const { return xr_runtime_choice_; }
    // Un ojo como vista secundaria aislada (sin historias ni trazado de
    // rayos). Para vistas sueltas; el casco usa renderXrStereo().
    void renderXrEye(const scene::Scene& scene, const scene::Camera& camera, int eye);
    void clearXrEye(int eye);
    // Una camara por ojo (como Unreal): los dos ojos son vistas principales
    // (TAA, trazado de rayos, SSR, GI, post-proceso: lo mismo que en el motor)
    // a la resolucion del casco, cada una con su propia historia temporal. Lo
    // que es del frame (sombras, simulaciones, cielo, exposicion, tiempo) lo
    // hace el primer ojo y el segundo lo reutiliza. `center`: la camara entre
    // los dos ojos que los cubre a ambos (xr().centerView()): las cascadas de
    // sombra salen de ella. La ventana pasa a ser el espejo.
    void renderXrStereo(const scene::Scene& scene, const std::array<scene::Camera, 2>& eyes,
                        const scene::Camera& center);
    // Estereo emulado (como -emulatestereo de Unreal): sin casco, los dos ojos
    // se dibujan igual que con el (estado temporal por ojo, lo del frame una
    // vez, espejo) pero sin imagenes de OpenXR. Para probar el render en
    // estereo (cramion_stereo_check). Las historias del ojo derecho se crean
    // en el siguiente applyPendingResize(); despues, renderStereoEmulated()
    // con los dos ojos y drawFrame() presenta el ultimo.
    void setStereoEmulation(bool on);
    bool stereoEmulation() const { return stereo_emulation_; }
    void renderStereoEmulated(const scene::Scene& scene, const std::array<scene::Camera, 2>& eyes,
                              const scene::Camera& center);
    // Una sola camara para los dos ojos (como la camara del jugador de
    // Unreal): se dibuja UNA vez, como la vista principal (TAA/DLSS/FSR, RT,
    // historias, auto-exposicion: lo mismo que se ve en el motor), a la
    // resolucion del casco, y la imagen va a los dos ojos. La ventana pasa a
    // ser el espejo (vista secundaria). `camera`: la de xr().centerView().
    void renderXrMono(const scene::Scene& scene, const scene::Camera& camera);

    // --- Escaladores de los fabricantes (TemporalUpscalers.h) ---
    // AMD FSR 3.1 (cualquier GPU; necesita amd_fidelityfx_vk.dll junto al
    // .exe) y NVIDIA DLSS 4 (RTX). Si el elegido no se puede usar, se escala
    // con el TAA del motor y upscalerStatus() dice por que.
    bool fsr3Supported() const;
    bool dlssSupported() const { return dlss_.available(); }
    const std::string& upscalerStatus() const { return upscaler_status_; }
    // El que esta escalando de verdad (FSR 3 / DLSS, o TAA si no se pudo).
    Upscaler activeUpscaler() const;

    // --- UI en el mundo (Canvas en modo Mundo, la de VR) ---
    // Lo que la aplicacion pinta de cada canvas (geometria de ImGui) y donde va
    // su panel. Se pinta en la siguiente vista y se dibuja en todas (ojos de
    // VR, vista de juego, Render Textures). Vacio = sin UI en el mundo.
    void setWorldUi(std::vector<WorldUiCanvas> canvases) { world_ui_pass_.setCanvases(std::move(canvases)); }

    // --- Render Textures (como los RenderTexture de Unity) ---
    // Una textura que se rellena con lo que ve una camara (Target Texture) y
    // que los materiales pueden leer (MaterialData::albedo_render_texture /
    // emissive_render_texture). Se guarda en sRGB (con el mismo tonemapping y
    // post-procesado que la pantalla). Devuelve el id (o -1).
    std::int32_t createRenderTexture(std::uint32_t width, std::uint32_t height);
    void resizeRenderTexture(std::int32_t id, std::uint32_t width, std::uint32_t height);
    void destroyRenderTexture(std::int32_t id);
    vk::Extent2D renderTextureExtent(std::int32_t id) const;
    // Vista para mostrarla en una interfaz (vale hasta que cambie la generacion).
    VkImageView renderTextureView(std::int32_t id) const;
    std::uint64_t renderTextureGeneration() const { return render_texture_generation_; }
    // Dibuja la escena desde `camera` (con la proporcion de la textura) y la
    // deja en la textura `id`. Un frame completo: llamar antes de drawFrame.
    // false si no se dibujo (id no valido, ventana minimizada, redimension).
    // `still`: una foto suelta (la del MCP), no una camara que se dibuja a
    // menudo. Si esta lejos de la vista principal dibuja sus propias sombras
    // lejanas (y la principal, al frame siguiente, las suyas otra vez).
    bool renderToTexture(const scene::Scene& scene, const scene::Camera& camera, std::int32_t id, bool still = false);
    // Lo que tiene la textura `id` en RGBA8 con gamma (como un PNG). Espera
    // a la GPU: para capturas (la camara del MCP), no para cada frame.
    bool readRenderTexture(std::int32_t id, asset::ImageRgba8& image);
    // Veces que se dibujo alguna el ultimo segundo (estadisticas).
    std::uint32_t renderTextureDraws() const { return render_texture_draws_; }

    // --- Video (VideoPlayer de CramionCore; ver VideoTextures.h) ---
    // Mismo espacio de ids que las Render Textures: renderTextureView,
    // renderTextureExtent y los materiales (albedo/emissive_render_texture)
    // valen igual. Su tamano no cambia mientras se reproduce: el compute escala.
    std::int32_t createVideoTexture(std::uint32_t width, std::uint32_t height);
    // Rara (al parar): la Render Texture fuera y lo interno retirado unos frames.
    void destroyVideoTexture(std::int32_t id);
    // A `id` (de video o una .crrt cualquiera). Copia los planos a un bufer de
    // CPU pendiente (solo el ultimo); la GPU lo recibe al grabar el siguiente
    // frame (drawFrame o renderToTexture, el primero), tras su fence.
    bool submitVideoFrame(std::int32_t id, const VideoUpload& upload);
    // Un video deja de escribir en `id` (una .crrt que sigue viva): suelta lo
    // interno (pendiente, planos Y/UV, imagen RGBA y sets; a 4K unos 45 MB),
    // retirado unos frames. La Render Texture conserva la ultima imagen.
    void releaseVideoFrames(std::int32_t id);
    // Plano de camara: 0 = lejano (sustituye el cielo), 1 = cercano (encima,
    // con su opacidad). id -1 = quitar. `aspect` como VideoUpload::aspect.
    void setVideoPlane(int plane, std::int32_t id, float alpha, int aspect);
    // Los planos solo se pintan en la vista de juego (sin las ayudas del
    // editor, ni Render Textures, ni VR en la Fase 1). Con false, en ninguna.
    void setVideoPlanesEnabled(bool enabled) { video_planes_enabled_ = enabled; }
    std::uint32_t viewSlot() const { return view_slot_; }
    VkImageView viewImageView(std::uint32_t slot) const {
        view_images_used_ = true;  // desde ahora se copia cada frame (recordViewCopy)
        return static_cast<VkImageView>(*view_images_[slot < kViewSlots ? slot : 0].view());
    }
    // Corte de camara (otra vista, un corte de una cinematica): las pasadas
    // temporales (GI, reflejos) no reutilizan el frame anterior.
    void invalidateHistory();
    // Origen flotante: todo el mundo se desplazo -offset (ver
    // CramionCore/ecs/FloatingOrigin.h). Mueve lo que el renderizador guarda
    // en coordenadas del mundo (secciones de bloques, sonda de reflexion) y
    // descarta lo que no se puede mover (historias de TAA/SSR/GI, sombras
    // guardadas, mapa de lluvia). setWorldOrigin fija el origen absoluto al
    // cargar una escena guardada lejos (las nubes lo usan para no saltar).
    void shiftOrigin(const core::Vec3& offset);
    void setWorldOrigin(double x, double y, double z) { world_origin_ = {x, y, z}; }
    vk::Extent2D sceneExtent() const { return ldr_color_.extent(); }
    std::uint64_t sceneImageGeneration() const { return scene_image_generation_; }

    // Materiales ya subidos de un modelo, editables en vivo.
    std::vector<SkinnedModel::Material>* materials(std::uint32_t model) {
        return model < skinned_models_.size() ? &skinned_models_[model].materials() : nullptr;
    }
    const VulkanDevice& device() const { return device_; }
    const VulkanSwapchain& swapchain() const { return swapchain_; }

    // Estadisticas de la ultima subida de mundo y del ultimo frame.
    std::uint64_t frameCount() const { return frame_count_; }
    std::uint32_t modelCount() const { return static_cast<std::uint32_t>(skinned_models_.size()); }
    std::uint64_t triangleCount() const { return triangle_count_; }

    // Frustum culling del ultimo frame (clusteres de geometria).
    std::uint32_t visibleSubmeshes() const { return visible_submeshes_; }
    std::uint32_t shadowSubmeshes() const { return shadow_submeshes_; }
    std::uint32_t totalSubmeshes() const { return total_submeshes_; }
    // Clusteres en el campo de vision que la oclusion descarto (frame reciente).
    std::uint32_t occludedSubmeshes() const { return occluded_submeshes_; }

private:
    void createCommandObjects();
    void createSyncObjects();
    // Imagenes intermedias que dependen del tamano de la ventana: HDR, SSAO,
    // cadena de bloom y la imagen de 8 bits que lee el FXAA.
    void createRenderTargets();
    void createUniformBuffers();
    void createDescriptors();
    // Rehace los descriptores que apuntan a imagenes del tamano de la ventana.
    void updateLightingDescriptors();
    void updatePostDescriptors();
    // `keep_targets`: nada mas que la presentacion ha cambiado (vsync, baja latencia). Si
    // de verdad todo sigue igual, los destinos de la escena se quedan.
    void recreateSwapchain(bool keep_targets = false);

    // `camera`: la de la escena, o la de una cara de la sonda de reflexion.
    void updateUniforms(const scene::Scene& scene, const scene::Camera& camera,
                        std::uint32_t frame_index);

    // --- Luces locales por clusteres (VulkanRendererLights.cpp) ---
    // Reparte cluster_lights_ (las que tocan la vista y no caben en GpuLights)
    // en los clusteres de la vista y las sube al buffer de este frame.
    // `screen_grid`: columnas y filas de pantalla (solo la vista principal; las
    // demas, una tesela con sus rebanadas de profundidad).
    void buildLightClusters(const core::Mat4& view_projection, const scene::Camera& camera, bool screen_grid,
                            std::uint32_t frame_index);
    void createLightClusterBuffers();
    void destroyLightClusterBuffers();
    // Bindings 29 y 30 del set de la iluminacion y 9 y 10 del set 2 del vidrio.
    void writeLightClusterDescriptors(std::uint32_t frame_index);

    // Sonda de reflexion: si toca (re)capturarla, empieza o sigue la captura.
    bool probeCaptureDue(const scene::Scene& scene);
    // Limites efectivos de la sonda (los de probe_limits_, o los del nivel de
    // la GPU si valen 0).
    std::uint64_t probeFaceInterval() const;
    float probeMinSeconds() const;
    float probeDrawDistance() const;
    // Todo lo que cambia la luz que ve la sonda, salvo la direccion del sol
    // (esa tiene su propio umbral): colores e intensidades, luces locales y
    // los interruptores que cambian el aspecto de la escena.
    std::vector<float> lightingSignature(const scene::Scene& scene) const;
    // Dibuja la cara que toca desde la sonda y la copia al cubo (con la sexta,
    // lo prefiltra). Se envia y se espera aparte, antes del frame normal.
    void captureProbeFace(const scene::Scene& scene);
    // Ultima cara de una captura ya terminada en la GPU (su fence): lee lo que
    // ve el cubo y lo pone en uso. Sin esperar: si aun no termino, otro frame.
    void finishProbeCapture();
    // El frame en si (drawFrame lo envuelve con la captura del DeviceLost).
    void drawFrameUnguarded(const scene::Scene& scene, bool present);
    void recordCommandBuffer(const vk::raii::CommandBuffer& cmd, std::uint32_t image_index,
                             std::uint32_t frame_index);
    void recordShadowPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Sombras lejanas (VulkanRendererFarShadows.cpp; scene/ShadowCascades.h):
    // que niveles se redibujan este frame, y dibujarlos en su capa del mapa.
    void planFarShadows(const scene::Camera& camera, const scene::DirectionalLight& sun, bool sun_cascades);
    void recordFarShadows(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // La capa, vacia y como textura, si aun no se dibujo nunca (los
    // descriptores del mapa la incluyen).
    void prepareFarShadowLayer(const vk::raii::CommandBuffer& cmd);
    void drawFarShadowTile(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, std::uint32_t tile);
    // Hasta donde hay algo que haga sombra lejos (m, desde la camara).
    float farShadowContent(const core::Vec3& from) const;
    // Que arboles hacen sombra en cada mapa que se dibuja este frame.
    void recordFoliageShadowCull(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, bool update_stats);
    void recordLocalShadowPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);

    // Huesos de todos los actores de este frame, en un solo storage buffer.
    void updateActors(const scene::Scene& scene, std::uint32_t frame_index);
    // Escena de rayos (VulkanRendererRayScene.cpp): la construye si hace
    // falta, actualiza el terreno y suma las instancias del terreno y de los
    // arboles cercanos a `instances`.
    // Oclusion del cielo desde arriba y autoenfoque suave (VulkanRendererSkyMap.cpp).
    bool skyMapWanted() const;
    void createSkyMap();
    void planSkyMap();  // en updateUniforms: si toca rehacerla y donde
    void recordSkyMap(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Agua: lo solido visto desde arriba, el mapa del fondo y las ondas de este
    // frame (VulkanRendererWaterMap.cpp).
    void recordWaterField(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Lo que el agua moja, sobre el G-buffer recien dibujado.
    void recordWaterWet(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // La escena a su copia para el agua, en computo (WaterSight::copyScene).
    void copySceneForWater(const vk::raii::CommandBuffer& cmd, bool with_mips);
    vk::raii::Pipeline water_solid_pipeline_{nullptr};
    void createDofFocus();
    void writeDofFocusDescriptors();
    void readDofFocus(std::uint32_t frame_index);
    void recordDofFocusMeasure(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    float smoothedDofFocus();
    void buildRayTracingScene(const scene::Scene& scene);
    void prepareRayTracingScene(const scene::Scene& scene, std::vector<RayTracing::Instance>& instances);
    // Tamano de las imagenes del trazado: bit 0 = sombras por rayos a
    // resolucion completa, bit 1 = acumulacion del path tracing, bit 2 = guias
    // del path tracing en tiempo real (Ray Reconstruction).
    std::uint32_t rayTargetsKey() const {
        if (!device_.rayTracingSupported()) return 0;
        return (rayTracingWanted() ? 1u : 0u) | (path_tracing_ ? 2u : 0u) | (pathTracingRealtimeWanted() ? 4u : 0u);
    }
    bool ensureBoneCapacity(std::uint32_t frame_index, std::size_t bone_count);  // true: lo rehizo (vacio)
    void writeBoneDescriptor(std::uint32_t frame_index);

    // Dibuja los actores en un mapa de sombras ya abierto. Con `range` > 0
    // (luz local) solo los que tocan la esfera de la luz y con los pipelines
    // de las luces locales; con 0, los de las cascadas (depth clamp).
    // `texel_world_size`: en las cascadas, lo que mide un texel; en una luz
    // local, lo que mide por cada metro de distancia a la luz.
    // Cache de las cascadas: lo estatico va a la cache; los animados, encima.
    // Solid: lo rigido, quieto o no, y de lo animado solo lo muy grande (el mapa
    // de lluvia: la mancha seca de quien anda iria un paso por detras de el).
    enum class ShadowActors : std::uint8_t { All, Static, Animated, Solid };
    const std::vector<std::uint32_t>& shadowCasters(float texel_world_size, ShadowActors which, std::uint32_t layer_mask);
    void recordActorShadows(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                            const core::Mat4& light_view_projection,
                            const core::Vec3& light_position = {}, float range = 0.0f,
                            float texel_world_size = 0.0f, ShadowActors which = ShadowActors::All,
                            std::uint32_t layer_mask = scene::kAllRenderLayers);
    // v42: lo mismo, por partes: la lista (prepareActorShadows), sus dibujos (un
    // tramo de ella, desde cualquier hilo) y lo que queda al juntar los tramos.
    struct ActorShadowJob {
        std::uint32_t frame_index = 0;
        core::Mat4 light_view_projection{};
        core::Vec3 light_position{};
        float range = 0.0f;
        float texel_world_size = 0.0f;
        ShadowActors which = ShadowActors::All;
        std::uint32_t layer_mask = scene::kAllRenderLayers;
        const std::vector<std::uint32_t>* casters = nullptr;  // en actor_draws_
        std::size_t candidates = 0;  // ellos y, detras, viewmodel_shadow_draws_
    };
    struct ActorShadowPiece {
        std::vector<std::uint32_t> visible;        // submallas de un actor (se reutiliza)
        std::vector<std::uint32_t> virtual_draws;  // los de geometria virtualizada
        std::uint32_t draw_calls = 0;
        std::uint32_t submeshes = 0;
        bool surface = false;  // dibujo la sombra de un vertex()
    };
    std::vector<ActorShadowPiece> shadow_pieces_;
    ActorShadowJob prepareActorShadows(std::uint32_t frame_index, const core::Mat4& light_view_projection,
                                       const core::Vec3& light_position, float range, float texel_world_size,
                                       ShadowActors which, std::uint32_t layer_mask);
    void recordActorShadowRange(const vk::raii::CommandBuffer& cmd, const ActorShadowJob& job, std::size_t first,
                                std::size_t last, ActorShadowPiece& piece);
    void finishActorShadows(const vk::raii::CommandBuffer& cmd, const ActorShadowJob& job, std::size_t pieces);
    // Abre la pasada de un mapa del sol, dibuja los actores (entre varios hilos si
    // son muchos) y la deja abierta para el terreno y lo demas.
    void beginSunMap(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const vk::RenderingInfo& info,
                     const vk::Viewport& viewport, const vk::Rect2D& scissor, int cascade,
                     const core::Mat4& light_view_projection, float texel_world_size, ShadowActors which);
    // LOD para las sombras de una cascada: el mas simple cuyo error no pasa
    // de `allowed` unidades del mundo (lo que mide un texel, por el factor
    // del presupuesto). No depende de la camara.
    std::uint32_t shadowLod(const SkinnedModel& model, float max_scale, float allowed) const;
    // Detalle de sombras con el que se dibujaron las cascadas guardadas.
    std::uint32_t cascade_detail_key_ = 0;
    bool actorsTouch(const core::Vec3& light_position, float range) const;
    void recordGeometryPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Dentro de un pase de geometria abierto: actores animados (culling en la
    // CPU, por su esfera) y clusteres de escenario (comandos indirectos que
    // escribio el culling en GPU en la fase `phase`).
    void drawCpuActors(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Viewmodel (RM-capas): los actores del arma en primera persona, antes que
    // todo, con el viewport comprimido a [0, viewmodel_depth_range_] (siempre
    // delante del mundo: no atraviesan paredes). `extent`: el del G-buffer.
    void drawViewmodelActors(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, vk::Extent2D extent);
    // Deja lista la pipeline del material (la estandar o la de su shader de
    // superficie) y rellena lo que el push constant lleva de ese shader.
    // `dissolve`: algun objeto del dibujo tiene opacidad por instancia < 1: la
    // pipeline con recorte aunque el material sea opaco (su disolucion por
    // tramado necesita el discard; la opaca no lo tiene, por el early-Z).
    void bindMaterialPipeline(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                              const SkinnedModel::Material& material, std::int32_t& bound_shader,
                              GpuSkinnedPush& push, bool dissolve = false);
    std::uint32_t pushSurfaceParams(std::uint32_t frame_index, const std::array<core::Vec4, asset::kSurfaceParamCount>& params);
    void drawGpuClusters(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                         std::uint32_t phase);
    // v42: lo mismo por partes. prepareClusterDraws busca los lotes que toca la
    // vista (shown_batches_) y deja listos los sets de la fase (false: nada que
    // dibujar); recordClusterBatches graba un tramo de ellos, desde cualquier hilo.
    bool prepareClusterDraws(std::uint32_t frame_index, std::uint32_t phase);
    void recordClusterBatches(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, std::uint32_t phase,
                              std::size_t first, std::size_t last);
    void recordSsaoPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordVolumetricPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordSsgiPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // GI horneada (VulkanRendererBaked.cpp).
    void createBakedGi();
    void destroyBakedGi();
    void updateBakedGiSets();
    // Lightmaps (VulkanRendererLightmaps.cpp): atlas (binding 7 del set de la
    // geometria) y registros por instancia (binding 8, por frame en vuelo).
    void createLightmapResources();
    void destroyLightmapResources();
    void writeLightmapDescriptors(std::uint32_t frame_index);
    void uploadLightmaps();
    void writeLightmapRecords(const scene::Scene& scene, std::uint32_t frame_index);
    bool ensureLightmapRecordCapacity(std::uint32_t frame_index, std::size_t count);  // true: lo rehizo (vacio)
    bool drawRecordLightmaps() const;  // los registros llevan su rectangulo del atlas
    // --- Formas de mezcla (VulkanRendererMorph.cpp) ---
    // Al empezar updateActors (vista principal: los pesos de ahora pasan a ser
    // "los del frame anterior").
    void beginMorph(bool main_view);
    // El actor tiene algun peso distinto de 0 (o lo tenia el frame anterior):
    // su instancia deformada (indice en morph_instances_) o UINT32_MAX.
    std::uint32_t addMorphInstance(const scene::Scene& scene, const scene::Actor& actor, std::uint64_t identity,
                                   bool main_view);
    // Tras los huesos del frame anterior: la region de las posiciones de
    // antes de las instancias (vectores de movimiento; un vec4 por vertice).
    void reserveMorphPrevious();
    // Con los huesos de un hueco de frame ya escritos: sus pesos, el buffer de
    // vertices por instancia y (sin compute) los vertices deformados en la CPU.
    void writeMorphFrame(std::uint32_t frame_index);
    // morph.comp de las instancias (una vez por hueco y writeMorphFrame: lo
    // llaman recordCommandBuffer y recordShadowPass, el primero que llegue).
    // Tambien deja a la escena de rayos los vertices deformados del hueco.
    void recordMorph(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void destroyMorphResources();
    // weather.lightmap (modo, fuerza de la sombra horneada, vista de depuracion).
    core::Vec4 lightmapUniform(const core::Vec3& sun_direction) const;
    // La vista de depuracion de los lightmaps de este dibujo (0 = ninguna).
    int lightmapDebugView() const;
    void recordSsrPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Guarda los reflejos y la luz rebotada filtrados de este frame como
    // historia del siguiente.
    void recordFilterHistoryCopies(const vk::raii::CommandBuffer& cmd);
    // Escribe en `target`: la imagen HDR, o la de la captura de la sonda.
    void recordLightingPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                            const VulkanImage& target);
    // Vidrio (ventanas) sobre la imagen HDR ya iluminada, con reflejos
    // (glass.frag). Va justo despues de la iluminacion.
    void recordGlassPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordWaterPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Copia la imagen HDR (lo que hay detras) a glass_source_ y deja la
    // profundidad lista para probarse: la leen el vidrio y el agua.
    // `with_mips`: tambien sus mips (los conos de reflejo del agua).
    void copySceneForTransparency(const vk::raii::CommandBuffer& cmd, bool with_mips = false);
    void updateGlassDescriptors();
    void recordSkyLutPass(const vk::raii::CommandBuffer& cmd);
    // Mapa de lluvia (la escena vista desde arriba). Una vez: el escenario no
    // se mueve.
    void recordRainMap(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Nubes volumetricas (leen la LUT del cielo y la profundidad de la escena:
    // van despues del SSAO, que la deja como textura).
    void recordCloudPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordBloomPass(const vk::raii::CommandBuffer& cmd);
    void recordLightShaftPass(const vk::raii::CommandBuffer& cmd);
    void recordAutoExposurePass(const vk::raii::CommandBuffer& cmd);
    void recordAutoExposurePass(const vk::raii::CommandBuffer& cmd, const vk::raii::DescriptorSet& histogram_set, vk::Extent2D extent);
    void recordCompositePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Contorno de seleccion sobre la imagen compuesta (si hay seleccion).
    void recordOutlinePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Contornos de juego (game_outlines_) sobre la imagen compuesta.
    void recordGameOutlinePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Particulas sobre la imagen HDR (despues del vidrio, antes del bloom).
    void recordParticlePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Buffer de distorsion (distortion_): lo borra y dibuja las particulas de
    // distorsion si `draw` (las particulas se prepararon este frame). Se llama
    // cada frame: sin ellas solo borra una vez. `vfx_draw`: se grabo el pase
    // del VFX Graph este frame (sus efectos con mezcla Distorsion tambien).
    void recordDistortionPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, bool draw,
                              bool vfx_draw = false);
    // Sprites 2D (VulkanRendererSprites.cpp), antes de las particulas.
    void recordSpritePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Liquidos (VulkanRendererFluid.cpp): profundidad, grosor, suavizado y sombreado.
    void recordFluidPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordFluidPrepare(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordFluidWet(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    FluidView fluidView(std::uint32_t frame_index) const;
    // VFX Graph (VulkanRendererVfx.cpp): simulacion en la GPU y dibujo sobre la HDR.
    void recordVfxPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void updateFireVolumes(std::uint32_t frame_index, const GpuCamera& camera, const GpuLights& lights);  // VulkanRendererFire.cpp
    void recordFireComposite(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    PostProcessSettings firePost(PostProcessSettings s) const;  // con la calidad del fuego que toca
    void recordFirePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Lluvia, nieve, polvo, salpicaduras y rayos (sistema de ambiente).
    void recordPrecipitationPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordWeaponTrailPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Picking: los actores bajo el pixel pedido en la imagen de IDs.
    void recordPickPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Gizmos 3D (overlay_geometry_) sobre la imagen compuesta, con profundidad.
    void recordOverlayPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordWorldUiPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordPostProcessPass(const vk::raii::CommandBuffer& cmd, std::uint32_t image_index);

    // Subsistemas, declarados en orden de creacion (se destruyen al reves).
    VulkanInstance instance_{};
    VulkanSurface surface_{};
    VulkanDevice device_{};
    VulkanSwapchain swapchain_{};
    GBuffer gbuffer_{};

    // HDR lineal: la escribe la iluminacion y la leen el bloom y la
    // composicion.
    VulkanImage scene_color_{};
    // Copia de scene_color_ antes del vidrio: lo que el vidrio refleja (no
    // puede leer la imagen en la que esta dibujando). Con mips, que solo se
    // rellenan (y se leen) para el agua.
    VulkanImage glass_source_{};
    bool water_depth_drawn_ = false;  // este cuadro vale, y se puede leer
    VulkanImage water_depth_{};  // profundidad del agua: la de la escena + las olas
    // Resultado de la composicion (tono + gamma); lo lee el FXAA.
    VulkanImage ldr_color_{};
    // r = oclusion ambiental, g = profundidad lineal (para el desenfoque).
    VulkanImage ssao_image_{};
    // Vacia, de 1x1 (nada dispersado): el hueco de la luz volumetrica en 2D que
    // declara water.frag. El aire va en air_volume_.
    VulkanImage volumetric_image_{};
    // Luz rebotada (rgb) y visibilidad del cielo (a), a media resolucion. La
    // de este frame sin filtrar (rt_gi.comp o ssgi.frag) pasa por el filtro
    // SVGF: acumulacion temporal (gi_temporal.comp) y kGiAtrousIterations
    // pasadas espaciales (gi_atrous.comp). Salvo gi_raw_, todas viven en
    // layout General (las escriben y leen compute shaders).
    VulkanImage gi_raw_{};
    // Profundidad lineal, normal y pendiente de cada texel, juntas
    // (gi_guide.comp): las leen el trazado, el filtro y la iluminacion.
    VulkanImage gi_guide_{};
    VulkanImage gi_temporal_{};         // acumulada
    VulkanImage gi_variance_{};         // su varianza de luminancia
    VulkanImage gi_moments_{};          // E[L], E[L^2], frames de historia, profundidad
    VulkanImage gi_moments_history_{};  // los del frame anterior
    VulkanImage gi_history_{};          // primera pasada espacial: historia del color
    std::array<VulkanImage, 2> gi_filter_{};           // ping-pong del filtro espacial
    std::array<VulkanImage, 2> gi_filter_variance_{};
    VulkanImage gi_image_{};            // resultado: lo lee la iluminacion
    // Reflejos de pantalla (rgb) y su confianza (a), a resolucion completa:
    // los trazados (ssr.frag) y los filtrados en el espacio (ssr_resolve.frag,
    // los que lee la iluminacion: ssr_image_).
    VulkanImage ssr_raw_{};
    // Piramides del SSR: profundidad minima de este frame y la imagen HDR del
    // frame anterior con mips (la historia que leen el SSR, la GI y los rayos).
    SsrPyramids ssr_pyramids_{};
    // Vista-proyeccion, con su jitter, de la vista que escribio la historia
    // (recordFilterHistoryCopies), y la de este frame (updateUniforms).
    core::Mat4 scene_history_view_projection_ = core::Mat4::identity();
    core::Mat4 current_jittered_view_projection_ = core::Mat4::identity();
    // La vista principal con su jitter: la de este frame y la del anterior.
    // Con la anterior reproyectan los filtros temporales de las sombras, los
    // reflejos y la GI: sus historias se escribieron en esos pixeles (con la
    // de sin jitter, la lectura caia hasta medio pixel desplazada).
    core::Mat4 main_jittered_view_projection_ = core::Mat4::identity();
    core::Mat4 history_jittered_view_projection_ = core::Mat4::identity();
    // La proyeccion con el jitter del TAA de este frame (sin escalado
    // temporal, la misma que camera_projection_). Con ella (y con
    // current_jittered_view_projection_) se dibujan los VFX, las particulas,
    // la lluvia y los sprites: lo mismo que lo opaco y que su depth. Sin
    // jitter, la historia del TAA los emborronaba (~1 px interno).
    core::Mat4 jittered_projection_ = core::Mat4::identity();
    // Sombras por rayos de las luces locales (rt_shadows.comp): por pixel, las
    // 4 luces que mas aportan, cada canal = (luz + 1) * 32 + visibilidad (0..31).
    VulkanImage rt_shadow_mask_{};
    // Su acumulacion en el tiempo (rt_shadow_temporal.comp, RGBA16UI: (luz + 1)
    // << 10 | visibilidad 0..1023): la lee la iluminacion; y la copia que es la
    // historia del frame siguiente. Las dos viven en General.
    VulkanImage rt_shadow_accum_{};
    VulkanImage rt_shadow_history_{};
    // Profundidad lineal de la historia (R32F, la escribe rt_shadow_spatial.comp):
    // el filtro temporal tira la historia que es de otra superficie.
    VulkanImage rt_shadow_depth_history_{};
    // Radio del filtro espacial por luz (RGBA8, de rt_shadow_temporal.comp).
    VulkanImage rt_shadow_penumbra_{};
    bool rt_shadow_history_valid_ = false;
    ComputePass rt_shadow_temporal_pass_{};
    std::vector<vk::raii::DescriptorSet> rt_shadow_temporal_sets_;  // [frame + ojo * kMaxFramesInFlight]
    // Filtro espacial de la penumbra (rt_shadow_spatial.comp): historia ->
    // acumulada (lo que lee la iluminacion).
    ComputePass rt_shadow_spatial_pass_{};
    std::vector<vk::raii::DescriptorSet> rt_shadow_spatial_sets_;  // [frame + ojo * kMaxFramesInFlight]
    bool rt_shadows_this_frame_ = false;
    // Se decide al preparar las luces del frame (updateUniforms): rayos
    // activos, vista de pantalla y alguna luz local con sombra.
    bool rt_shadows_planned_ = false;
    std::uint32_t rt_shadow_flags_ = 0;  // 1 = luces locales, 2 = sol
    // Todo lo que proyecta sombra este frame esta en la escena de rayos (lo
    // pone updateActors). Entonces las sombras por rayos sustituyen a los
    // mapas en la iluminacion (bit 4 de lights.rt_shadows.x) en vez de
    // quedarse con la mas oscura de las dos: sin penumbras dobles ni el acne
    // y las sombras de contacto del mapa. Si falta alguno (personajes sin
    // BLAS), el minimo de siempre, para que no pierdan su sombra.
    bool rt_shadow_casters_complete_ = false;
    void recordRtShadowPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Filtro de los reflejos por rayos (rt_reflection_temporal.comp y
    // kReflectionAtrousIterations pasadas de rt_reflection_atrous.comp): la
    // acumulada de este frame (rgb + varianza), sus momentos, sus historias
    // y el ping-pong del filtro espacial. La ultima pasada escribe ssr_image_.
    VulkanImage rt_reflection_temporal_{};
    VulkanImage rt_reflection_moments_{};
    VulkanImage rt_reflection_history_{};
    VulkanImage rt_reflection_moments_history_{};
    VulkanImage rt_reflection_filter_{};
    // De la temporal al a trous: x = distancia al impacto (mediana 3x3),
    // y = frames de historia.
    VulkanImage rt_reflection_aux_{};
    bool rt_reflection_history_valid_ = false;
    ComputePass rt_reflection_temporal_pass_{};
    ComputePass rt_reflection_atrous_pass_{};
    std::vector<vk::raii::DescriptorSet> rt_reflection_temporal_sets_;  // [frame + ojo * kMaxFramesInFlight]
    std::vector<vk::raii::DescriptorSet> rt_reflection_atrous_sets_;    // [frame * kIterations + pasada]
    // Este frame ssr_image_ la escribio el filtro de los reflejos por rayos
    // (compute, layout General) y no el filtro del SSR (destino de color).
    bool ssr_image_from_compute_ = false;
    // Reflejos apagados: ssr_image_ ya tiene ceros (lo que escribe el SSR
    // apagado) y sigue como textura, asi que este frame no se toca.
    bool ssr_zeroed_ = false;
    bool ssr_skipped_ = false;
    vk::raii::DescriptorPool rt_filter_pool_{nullptr};
    void recordRtReflectionFilter(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    VulkanImage ssr_image_{};
    std::array<VulkanImage, kBloomLevels> bloom_levels_{};
    // Radiancia del cielo en cada direccion (no depende de la ventana).
    VulkanImage sky_lut_{};
    // IBL: entorno prefiltrado, irradiancia y LUT de la BRDF, sacados del
    // cielo cada frame.
    IblProbe ibl_probe_{};
    // Rayos de luz, a media resolucion.
    VulkanImage light_shafts_{};
    // Desplazamiento en UV de las particulas de distorsion (RG16F, resolucion
    // interna; ParticlePass::kDistortionFormat). Lo lee composite.frag.
    VulkanImage distortion_{};
    bool distortion_dirty_ = true;  // tiene algo (o nunca se borro): hay que borrarlo
    // Escalado (resolucion de pantalla): resultado del TAA/EASU, historia del
    // TAA, imagen final (tras la nitidez) y la profundidad escalada para los
    // gizmos.
    VulkanImage upscale_target_{};
    VulkanImage taa_history_{};
    VulkanImage upscaled_color_{};
    // Cadena corta de FSR 1 (recordEarlyPostChain): composicion a la
    // resolucion interna en 8 bits, despues EASU y RCAS sobre esa imagen.
    VulkanImage early_ldr_{};       // composicion (interna)
    VulkanImage early_upscaled_{};  // EASU (pantalla); RCAS escribe ldr_color_
    FullscreenPass easu_ldr_pass_{};
    FullscreenPass rcas_ldr_pass_{};
    vk::raii::DescriptorPool early_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> early_composite_sets_;
    std::vector<vk::raii::DescriptorSet> early_easu_sets_;
    std::vector<vk::raii::DescriptorSet> early_rcas_sets_;
    std::vector<vk::raii::DescriptorSet> early_histogram_sets_;  // auto-exposicion de la cadena corta
    bool early_post_active_ = false;  // este frame va por la cadena corta
    VulkanImage output_depth_{};
    bool output_depth_blit_ = false;
    // Mapa de lluvia: profundidad de la escena desde arriba (lo que tiene algo
    // encima no se moja) y su muestreador (sin comparacion).
    VulkanImage rain_map_{};
    // Zona inundada (la pinta skinned.frag con la lluvia).
    core::Vec2 water_center_{};
    core::Vec2 water_radii_{};
    bool water_enabled_ = true;
    vk::raii::Sampler rain_sampler_{nullptr};
    core::Mat4 rain_view_projection_ = core::Mat4::identity();
    bool rain_map_ready_ = false;
    // En un mundo grande (o de bloques) el mapa de lluvia sigue a la camara:
    // donde se centro, si los bloques cambiaron desde entonces y cuadros desde
    // que se dibujo. placeRainMap decide y coloca; recordRainMap dibuja.
    void placeRainMap();
    // Lluvia en la lente: lo que hay del mapa encima de la camara, leido en la CPU unos
    // cuadros despues (kLensProbe^2 texeles), y lo mojada que esta.
    static constexpr std::uint32_t kLensProbe = 7;
    struct LensProbe {
        VulkanBuffer texels;
        float camera_depth = 0.0f;  // la de la camara en ese mapa
        bool written = false;
    };
    void updateLensRain();
    void recordLensProbe(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    std::vector<LensProbe> lens_probes_;
    bool rain_on_lens_ = true;
    float lens_open_ = 0.0f;  // 0 = a cubierto, 1 = a la intemperie
    float lens_rain_ = 0.0f;
    float lens_look_ = 0.0f;  // lo que mira hacia arriba (-1..1)
    bool rain_map_due_ = false;
    bool rain_map_follows_ = false;
    float rain_map_half_ = 0.0f;
    float rain_map_height_ = 280.0f;
    core::Vec3 rain_lean_{};  // m que el viento lleva a la lluvia por metro de caida
    core::Vec3 rain_map_center_{};
    bool rain_map_voxels_dirty_ = false;
    std::uint32_t rain_map_frames_ = 0;
    std::vector<VulkanBuffer> weather_buffers_;
    std::vector<Decal> decals_;
    // Ranura de loadDecalTexture -> capa del atlas + 1 (0 = aun cargandose o
    // sin sitio: el decal se dibuja sin esa imagen).
    std::array<int, kMaxDecalTextures> decal_layers_{};
    std::array<std::filesystem::path, kMaxDecalTextures> decal_texture_paths_;
    DecalAtlas decal_atlas_;
    VulkanTexture decal_white_;
    VulkanTexture close_detail_;
    vk::raii::Sampler decal_sampler_{nullptr};
    // Los decals de cada hueco de frame (GpuDecalBuffer, binding 9 del set de
    // la geometria) y lo que se junta en la CPU (sin reservar cada frame).
    std::vector<VulkanBuffer> decal_buffers_;
    std::vector<GpuDecal> decal_scratch_;
    std::vector<std::uint32_t> decal_mask_scratch_;
    int decalLayer(int slot) const {
        return slot >= 0 && slot < static_cast<int>(kMaxDecalTextures) ? decal_layers_[static_cast<std::size_t>(slot)] - 1
                                                                       : -1;
    }
    // El atlas de los decals en el set de geometria. `frame` < 0: todos
    // los frames (al crear, con la GPU parada); si no, solo el de ese hueco
    // (con su fence esperada).
    void writeDecalTextureDescriptors(int frame = -1);
    // Detalle de cerca de los modelos (CloseDetail.h): su imagen y el binding
    // de cada frame (se reescribe con cada sampler nuevo, con la GPU parada).
    void createCloseDetail();
    void writeCloseDetailDescriptors();
    // Huecos de frame (bit por hueco) cuyo set aun no tiene las texturas de
    // decal de ahora: drawFrame los escribe al esperar su fence (sin waitIdle
    // al cargar una textura de decal).
    std::uint32_t decal_sets_dirty_ = 0;
    // Texturas de decal leyendose (stbi) en un hilo de streaming: la ranura
    // queda apartada (su ruta) y el decal va sin esa imagen hasta que llega
    // (adoptDecalTextures, al empezar cada frame, la sube a su capa del atlas
    // sin esperar a la GPU). Antes, en el hilo principal.
    struct DecalTextureLoad {
        std::atomic<int> state{0};  // 0 = en curso, 1 = lista, 2 = fallo
        std::vector<std::uint8_t> pixels;  // RGBA8
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool reload = false;  // la imagen cambio en disco: encima de su capa
    };
    std::array<std::shared_ptr<DecalTextureLoad>, kMaxDecalTextures> decal_loads_{};
    // Fecha del archivo de cada ranura: si cambia (misma ruta, imagen nueva),
    // loadDecalTexture la relee en su capa.
    std::array<std::filesystem::file_time_type, kMaxDecalTextures> decal_texture_stamps_{};
    void startDecalTextureLoad(std::uint32_t slot, const std::filesystem::path& file, bool reload);
    void adoptDecalTextures();
    float wetness_ = 0.0f;
    float puddles_ = 0.0f;
    float weather_time_ = 0.0f;
    bool rain_enabled_ = true;

    // Nubes volumetricas: la capa entera (rayos, historia y sombra).
    VolumetricClouds clouds_{};
    // Cielo fotografiado (opcional).
    EnvironmentMap environment_{};
    CloudSettings cloud_settings_{};
    SkyColorSettings sky_colors_{};
    core::Vec3 sun_disk_tint_{1.0f, 1.0f, 1.0f};  // setSunDiskTint
    double cloud_wind_offset_[2] = {0.0, 0.0};  // lo que ha avanzado el viento (m)
    // Sonda de reflexion de la escena y la imagen HDR donde se dibuja cada
    // cara antes de copiarla al cubo (no se usa la del frame: el SSR y la GI
    // del siguiente la leen como frame anterior).
    ReflectionProbe reflection_probe_{};
    // Sondas colocadas: las de la escena, los cubos horneados (copia en la
    // CPU: se vuelven a guardar al hornear solo algunas) y el id de cada capa.
    std::vector<PlacedReflectionProbe> placed_probes_;
    std::vector<BakedReflectionCube> placed_cubes_;
    std::vector<PlacedProbeId> placed_cube_ids_;
    bool placed_probes_enabled_ = true;
    bool baking_reflection_ = false;  // horneando: la captura no se refleja en las sondas colocadas
    std::uint32_t placed_active_count_ = 0;
    // Las sondas colocadas de esta vista en el UBO de las luces (al final).
    // En el modo compatible, ademas, el cubo de la elegida en el binding 18
    // del set de iluminacion de `frame_index` y en el 7 de su set del vidrio
    // (tras la espera de su fence).
    void fillPlacedProbes(GpuLights& light_data, const core::Vec3& eye, std::uint32_t frame_index);
    // El array de cubos en el binding 31 de la iluminacion y en el 12 del
    // vidrio y el agua (todos los sets); en el modo compatible, el binding 18
    // (y el 7 del vidrio) vuelve al cubo de la camara (compat_probe_bound_ = -1).
    void writePlacedProbeDescriptors();
    // Modo compatible: que cubo suelto hay en el binding 18 de cada set de
    // iluminacion y en el 7 del vidrio del mismo hueco (-1 = el de la sonda de
    // la camara, el de siempre).
    std::array<int, kMaxFramesInFlight> compat_probe_bound_{};
    void bindCompatPlacedProbe(std::uint32_t frame_index, int cube);
    // La sombra del sol de las plantas (TerrainPass::plantShadowView): sus mapas
    // se hacen al aparecer las primeras y se sueltan sin ellas. Los sets de este
    // hueco (tras la espera de su fence), si apuntan a otros, se reescriben.
    void bindPlantShadow(std::uint32_t frame_index);
    std::array<std::uint32_t, kMaxFramesInFlight> plant_shadow_bound_{};
    // GTAO: misma disposicion que ssao_pass_ (usa ssao_sets_), con push constants.
    FullscreenPass gtao_pass_{};
    bool gtao_requested_ = false;
    float contact_ao_ = 1.0f;
    float contact_ao_radius_ = 0.25f;  // m
    // Formato de la imagen del SSAO: RGBA16F donde puede ir el GTAO (guarda la
    // normal doblada en ba); RG16F, como antes, en el modo compatible y en
    // gama baja (solo SSAO: sin el doble de memoria y ancho de banda). El
    // nivel de la GPU se decide antes de crear la imagen y no cambia.
    vk::Format ssaoFormat() const {
        return device_.compatMode() || hardware_.tier == HardwareTier::Low ? kSsaoFormat : kGtaoFormat;
    }
    // Trazado de rayos: estructuras de aceleracion y pases de GI y reflejos.
    RayTracing ray_tracing_{};
    VulkanImage probe_capture_{};

    // Auto-exposicion: histograma (se vacia solo cada frame), estado
    // persistente y una copia por frame en vuelo para leerla en la CPU.
    VulkanBuffer histogram_buffer_{};
    VulkanBuffer exposure_buffer_{};
    std::vector<VulkanBuffer> exposure_readback_;

    ShadowMap shadow_map_{};
    LocalShadowMaps local_shadow_maps_{};
    LightingPass lighting_pass_{};
    PostProcessPass post_process_pass_{};
    SkinnedPass skinned_pass_{};
    FullscreenPass ssao_pass_{};
    FullscreenPass bloom_down_pass_{};
    FullscreenPass bloom_up_pass_{};
    FullscreenPass composite_pass_{};
    FullscreenPass sky_lut_pass_{};
    FullscreenPass ssgi_pass_{};
    FullscreenPass baked_gi_pass_{};
    vk::raii::DescriptorPool baked_gi_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> baked_gi_sets_;
    VulkanBuffer baked_probe_buffer_;
    VulkanBuffer baked_volume_buffer_;
    BakedLighting baked_;
    LightingMode lighting_mode_ = LightingMode::Realtime;
    std::uint32_t baked_volume_count_ = 0;
    VulkanBuffer baked_surface_keys_;    // lightmap de superficie: tabla hash
    VulkanBuffer baked_surface_texels_;
    std::uint32_t baked_surface_capacity_ = 0;
    // Sondas dinamicas (DDGI): las de los volumenes horneados se actualizan
    // con rayos, unas pocas por frame (rt_probes.comp).
    bool dynamic_probes_ = false;
    std::uint32_t debug_skip_ = 0;
    float mobile_actor_distance_ = 0.0f;  // NOCHE-PERF (setMobileActorDistance)
    int actor_detail_ = 2;                // MALLAS-DETALLE (setActorDetail)
    std::uint32_t culled_detail_shadows_ = 0;  // MALLAS-DETALLE: piezas diminutas sin sombra este frame
    std::uint32_t culled_far_ = 0;        // NOCHE-PERF: actores fuera por distancia (movil) este frame
    std::uint32_t dynamic_probes_per_frame_ = 256;
    std::uint32_t dynamic_probe_cursor_ = 0;
    std::uint32_t baked_probe_count_ = 0;
    // Lightmaps (.crbake v4).
    LightmapAtlas lightmap_atlas_;
    std::vector<VulkanBuffer> lightmap_record_buffers_;  // GpuLightmapRecord por hueco de huesos
    std::vector<GpuLightmapRecord> lightmap_record_staging_;
    bool lightmaps_uploaded_ = false;
    bool sun_bake_mode_ = false;
    std::uint64_t baked_generation_ = 0;
    float exposure_override_ = 0.0f;
    float lightmap_ao_ = 1.0f;
    vk::raii::DescriptorSetLayout probe_update_layout_{nullptr};
    vk::raii::DescriptorPool probe_update_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> probe_update_sets_;
    FullscreenPass ssr_pass_{};
    FullscreenPass ssr_resolve_pass_{};
    ComputePass gi_temporal_pass_{};
    ComputePass gi_atrous_pass_{};
    ComputePass gi_guide_pass_{};
    FullscreenPass light_shaft_pass_{};
    // Escalado: TAA/TAAU, FSR 1 (EASU) y la nitidez (RCAS).
    FullscreenPass taa_pass_{};
    FullscreenPass easu_pass_{};
    FullscreenPass rcas_pass_{};
    ComputePass histogram_pass_{};
    ComputePass exposure_average_pass_{};

    // Modelos con esqueleto en la GPU, en el mismo orden que Scene::models().
    std::vector<SkinnedModel> skinned_models_;
    // Modelos reemplazados por uploadModel: se destruyen cuando ya ningun
    // frame en vuelo puede usarlos.
    struct RetiredModel {
        SkinnedModel model;
        std::uint32_t frames_left = 0;
    };
    std::vector<RetiredModel> retired_models_;
    // Los que conoce el trazado de rayos. Sus texturas son tambien de la escena de
    // rayos (RayTracing::updateModelTextures): si el streaming los saca se siguen
    // viendo en los rayos, y si cambian de detalle la de antes se suelta.
    std::uint32_t ray_traced_models_ = 0;
    // Residencia (setModelStreaming): fuera de la GPU, lo grande que se vio cada
    // modelo este frame (pixeles) y desde cuando no se ve.
    bool model_streaming_ = true;
    float streaming_min_pixels_ = 0.5f;
    float streaming_idle_seconds_ = 5.0f;
    float streaming_relaxed_seconds_ = 30.0f;
    std::vector<bool> model_evicted_;
    // Subiendo de vuelta un modelo que salio (no es un cambio: la escena de
    // rayos conserva su copia) y los que estaban fuera al construirla.
    bool streaming_restore_ = false;
    std::vector<bool> rt_scene_evicted_;
    // Los modelos que entraron en la escena de rayos (tenian instancias al
    // construirla) o que la piden: uno que se dibuja sin estar se apunta y la
    // pide otra vez; la siguiente le hace BLAS aunque ya no se dibuje.
    std::vector<bool> rt_scene_used_;
    std::vector<float> model_pixels_;
    // Para elegir los mips de sus texturas (asset::TextureDetail): los pixeles de
    // salida que mide el radio de cada modelo a la distancia de su punto mas
    // cercano (la mayor de sus instancias y vistas de este frame) y, de los que
    // alguna vez se subieron, los texeles de sus texturas en ese radio y su caja.
    std::vector<float> model_texel_need_;
    struct ModelTexels {
        float texels = -1.0f;  // -1 = no se sabe
        core::Vec3 box_min{};
        core::Vec3 box_max{};
        bool rigid = false;  // la caja vale (un solo hueso)
    };
    std::vector<ModelTexels> model_texels_;
    // Pixeles de salida que mide 1 m a 1 m de la camara (el sesgo de mips del
    // usuario incluido).
    float texelPixelsPerMeter(const scene::Camera& camera) const;
    float texelNeed(const scene::Actor& actor, const core::Vec3& eye, float pixels_per_meter, bool orthographic) const;
    // El detalle de las texturas de un modelo que pide `need` pixeles.
    int wantedTextureLod(std::uint32_t model, float need) const;
    // La ultima medida de la VRAM (streamModels, cada medio segundo): hay de sobra.
    bool vram_relaxed_ = false;
    bool texture_streaming_ = true;
    int texture_lod_bias_ = 0;
    // Con la VRAM justa, lo que se ve cada modelo se divide por esto para elegir su
    // detalle (1 = de sobra): lo pequeno en pantalla cede su sitio a lo que la llena.
    float texture_pixel_scale_ = 1.0f;
    bool texture_blocked_ = false;  // desde la ultima revision, algo no cupo
    int texture_lowering_ = 0;      // modelos que ya piden menos y aun no han bajado
    float texture_hold_ = 0.0f;     // s que se espera para volver a pedir mas (crece cada vez que no cabe)
    std::chrono::steady_clock::time_point texture_hold_until_{};
    core::Vec3 texture_hold_camera_{};  // donde estaba la camara al contar esa espera
    std::chrono::steady_clock::time_point texture_scale_at_{};
    std::vector<std::chrono::steady_clock::time_point> model_lod_retry_;  // no cupo: cuando volver a probar
    int upload_texture_lod_ = 0;  // el detalle de texturas del uploadModel en curso
    std::vector<std::chrono::steady_clock::time_point> model_lod_since_;  // desde cuando pide menos detalle
    std::vector<std::chrono::steady_clock::time_point> model_last_seen_;
    void evictModel(std::uint32_t index);
    void streamModels(const scene::Scene& scene);
    // Subidas del streaming en hilos aparte (volver a la GPU, cambiar el
    // detalle de las texturas): el modelo se crea entero en otro hilo y el
    // principal solo lo pone en su sitio al terminar (sin esperar a la GPU).
    // Estado compartido con el hilo de streaming (VulkanDevice::
    // runStreamingTask): en cola, en marcha, terminado o cancelado. Definido
    // en VulkanRendererSkyMap.cpp.
    struct ModelJobState;
    struct ModelJob {
        std::uint32_t index = 0;
        int texture_lod = 0;
        bool restore = false;  // volvia de fuera de la GPU
        bool append = false;   // modelo nuevo (uploadNewModels): entra en orden
        bool changed = false;  // otros datos (reuploadModelAsync): los rayos y las sombras tambien
        std::shared_ptr<ModelJobState> state;
    };
    // El hilo termino y la GPU ya copio todo lo del modelo (no bloquea).
    static bool modelJobReady(const ModelJob& job);
    // Saca el modelo de un trabajo listo (nulo si fallo).
    static std::unique_ptr<SkinnedModel> takeModelJob(ModelJob& job);
    // Espera a que el hilo termine (no a la GPU).
    static void waitModelJob(const ModelJob& job);
    std::vector<ModelJob> model_jobs_;
    // La escena va a cambiar un modelo (Scene::setModelWriteHook): los hilos
    // terminan y lo que traian se tira (seria de los datos de antes).
    std::shared_ptr<bool> model_jobs_alive_ = std::make_shared<bool>(true);
    bool modelJobPending(std::uint32_t index) const;
    // `texel_need` > 0: no se sabe aun que texturas tiene (SkinnedModel::create).
    void launchModelJob(const scene::Scene& scene, std::uint32_t index, int texture_lod, bool restore,
                        bool append = false, float texel_need = 0.0f);
    // Espera a los hilos de los modelos [first, last) y tira lo que traian.
    void finishModelJobs(std::uint32_t first = 0, std::uint32_t last = UINT32_MAX);
    // Suelta todos los modelos de la GPU (otra escena).
    void clearModels();
    void installModel(const scene::Scene& scene, std::uint32_t index, SkinnedModel fresh, bool restore);
    // --- Oclusion del cielo desde arriba (sin trazado de rayos) ---
    bool sky_occlusion_enabled_ = true;
    VulkanImage sky_map_terrain_{};  // profundidad desde arriba: solo el terreno
    VulkanImage sky_map_scene_{};    // y todo (terreno, escenario, arboles)
    bool sky_map_drawn_ = false;
    bool sky_map_redraw_ = false;    // planSkyMap pidio rehacerla este frame
    core::Vec3 sky_map_center_{};
    std::uint32_t sky_map_age_ = 0;  // frames desde que se dibujo
    core::Mat4 sky_map_view_projection_ = core::Mat4::identity();
    core::Vec4 sky_map_params_{};    // GpuLights::sky_map
    core::Vec4 sky_map_depth_{};     // GpuLights::sky_map_depth
    // --- Autoenfoque suave de la profundidad de campo ---
    ComputePass dof_focus_pass_{};
    vk::raii::DescriptorPool dof_focus_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> dof_focus_sets_;
    std::vector<VulkanBuffer> dof_focus_buffers_;  // por frame en vuelo (lectura en la CPU)
    std::vector<bool> dof_focus_pending_;
    float dof_focus_target_ = 10.0f;   // lo ultimo que midio la GPU (m)
    float dof_focus_current_ = -1.0f;  // el enfoque suavizado (m; < 0 = sin empezar)
    // --- Escena de rayos bajo demanda ---
    bool rt_scene_dirty_ = true;            // hay que (re)construirla antes de trazar
    bool rt_model_edit_pending_ = false;    // uploadModel cambio un modelo que ven los rayos
    std::chrono::steady_clock::time_point rt_model_edit_time_{};
    // Modelos que ya ven los rayos y han cambiado de geometria: entran otra vez
    // ellos solos, al poco (prepareRayTracingScene).
    struct RtChangedModel {
        std::uint32_t model = 0;
        std::chrono::steady_clock::time_point first{};  // desde cuando esta viejo
        std::chrono::steady_clock::time_point last{};   // su ultimo cambio
    };
    std::vector<RtChangedModel> rt_changed_models_;
    void rtModelChanged(std::uint32_t model);
    // Ultima reconstruccion de la escena de rayos (los terrenos que entran y
    // salen en streaming no la rehacen mas de una vez cada pocos segundos).
    std::chrono::steady_clock::time_point rt_scene_build_time_{};
    std::chrono::steady_clock::time_point rt_idle_since_{};  // desde cuando no se usa
    std::chrono::seconds rt_idle_wait_{10};                  // cuanto se guarda (1 s con la VRAM llena)
    bool rt_idle_ = false;
    std::uint32_t rt_targets_key_ = 0;      // rayTargetsKey() con el que se crearon los destinos
    std::uint32_t rt_extra_base_ = 0;       // indice del primer modelo extra (terreno, arboles)
    struct RtTerrain {
        std::uint32_t id = 0;
        std::uint32_t resolution = 0;
        std::uint32_t splat_resolution = 0;
        std::uint32_t cells = 0;
        std::uint32_t texture_size = 0;
        std::uint32_t extra = 0;    // malla extra de la escena de rayos
        std::uint32_t texture = 0;  // textura extra (su color)
        std::uint64_t height_revision = 0;
        std::uint64_t look_revision = 0;
        // Las fotos de su suelo que ya ven los rayos (RayTracing::setGround).
        const void* photos = nullptr;
        std::uint64_t photos_revision = 0;
        float photos_height = 0.0f;
        std::chrono::steady_clock::time_point last_update{};
        std::chrono::steady_clock::time_point last_texture{};
    };
    std::vector<RtTerrain> rt_terrains_;
    // Malla y color del terreno de la ultima escena de rayos: si no cambio,
    // reconstruirla no los vuelve a calcular.
    struct RtTerrainCache {
        std::uint32_t id = 0;
        std::uint64_t height_revision = 0;
        std::uint64_t look_revision = 0;
        std::uint32_t cells = 0;
        std::uint32_t texture_size = 0;
        std::vector<RayTracing::Vertex> vertices;
        std::vector<std::vector<std::uint8_t>> albedo;
        std::chrono::steady_clock::time_point job_time{};  // ultima tarea lanzada (esculpir: 4 por segundo)
    };
    std::vector<RtTerrainCache> rt_terrain_cache_;
    // Malla / color de un terreno calculandose en segundo plano (de su copia
    // de la CPU compartida e inmutable): se pasa a rt_terrain_cache_ cuando
    // termina. Una tarea como mucho por terreno.
    struct RtTerrainJob {
        std::uint32_t id = 0;
        std::uint32_t cells = 0;
        std::uint32_t texture_size = 0;
        std::uint64_t height_revision = 0;
        std::uint64_t look_revision = 0;
        bool want_vertices = false;
        bool want_albedo = false;
        std::atomic<bool> ready{false};
        std::vector<RayTracing::Vertex> vertices;   // los escribe la tarea
        std::vector<std::vector<std::uint8_t>> albedo;
    };
    std::unordered_map<std::uint32_t, std::shared_ptr<RtTerrainJob>> rt_terrain_jobs_;
    bool rt_async_terrain_ = true;
    // Pasa lo terminado a la cache y lanza lo que falte (hilo principal).
    void updateRtTerrainCache(const std::vector<TerrainPass::RayTracingSource>& sources);
    // Los trozos que entran o salen, en huecos de la escena de rayos ya hecha (uno
    // por frame). false = alguno no cabe: hay que rehacerla entera.
    bool placeRtTerrains(const std::vector<TerrainPass::RayTracingSource>& sources);
    std::array<std::int32_t, FoliagePass::kTrees> rt_species_extra_{};  // (-1 = sin malla)
    std::shared_ptr<const void> rt_tree_albedo_;  // la textura de los arboles que enlaza la escena de rayos
    std::uint64_t rt_species_revision_ = ~0ull;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> rt_tree_grid_;
    std::uint64_t rt_tree_grid_revision_ = ~0ull;
    std::vector<RayTracing::Instance> rt_tree_instances_;
    core::Vec3 rt_tree_center_{};
    core::Vec3 rt_tree_origin_{};
    float rt_tree_radius_ = 0.0f;  // m: hasta donde se eligieron
    bool rt_trees_valid_ = false;
    // Escala de las distancias de detalle de los arboles (resolucion,
    // campo de vision y presupuesto: ver FoliagePass::setLodScale).
    float foliage_lod_scale_ = 1.0f;

    // Lo que se dibuja de cada actor este frame.
    struct ActorDraw {
        std::uint32_t model = 0;
        core::Mat4 transform = core::Mat4::identity();
        std::uint32_t bone_offset = 0;
        core::Vec3 bounds_center{};
        float bounds_radius = 0.0f;
        // Modelos rigidos de un solo hueso (escenarios): cada submalla tiene
        // su caja en el mundo, en submesh_bounds_ a partir de este indice.
        // Los animados se descartan enteros por su esfera.
        // Las cajas de LOD0 solo estan si se dibuja con LOD0 (lod0_bounds):
        // con otro LOD no se calculan y quien las pida usa world_box.
        bool per_submesh = false;
        // Esta en la TLAS de este frame (lo pone updateActors al dar las
        // instancias a la escena de rayos): rigido con su BLAS ya construida
        // o personaje animado con hueco (RayTracing::setSkinnedInstances).
        // Los rayos ya lo ven: las cascadas del sol pueden saltarlo.
        bool in_tlas = false;
        bool lod0_bounds = false;
        std::uint32_t first_bounds = 0;
        // La union de esas cajas (y las del LOD; con otro LOD, tambien la del
        // modelo entero, asi que siempre cubre LOD0): si la luz no la toca,
        // ninguna submalla (una prueba en vez de una por submalla).
        core::Aabb world_box{};
        // Indice del actor en scene.actors() (para el contorno de seleccion).
        std::uint32_t scene_actor = 0;
        // Identidad estable (scene::Actor::id; sin ella, kIndexIdentity | su
        // indice): los vectores de movimiento de los huesos buscan con ella
        // sus matrices del frame anterior (BoneRange::id).
        std::uint64_t id = 0;
        bool cast_shadows = true;
        bool shadows_only = false;
        // Opacidad por instancia < 1 (scene::Actor::tint.w): se disuelve, con
        // la pipeline con recorte (bindMaterialPipeline).
        bool dissolve = false;
        // Fundido suave (scene::Actor::smooth_fade) con opacidad < 1: no va al
        // G-buffer; se dibuja mezclado en la pasada de los transparentes
        // (recordGlassPass, glass.frag con mezcla alfa). Su sombra, igual.
        bool smooth_fade = false;
        // Esa opacidad (0..1): la sombra se disuelve igual (recordActorShadows).
        float opacity = 1.0f;
        // Matrices en el buffer de huesos (huesos + la instancia, si hay).
        std::uint32_t bone_entries = 0;
        // LOD elegido este frame (0 = la malla original) y, si no es 0, las
        // cajas en el mundo de sus submallas en lod_bounds_.
        std::uint32_t lod = 0;
        // Animados: el LOD de sus sombras del sol (con el error de siempre;
        // el de la camara es mas estricto, kAnimatedLodPixels).
        std::uint32_t shadow_lod = 0;
        std::uint32_t first_lod_bounds = 0;
        // Escala mayor del objeto (el error de los LODs va en unidades del
        // modelo).
        float max_scale = 1.0f;
        // Su caja en el mundo, para la distancia con que se elige el LOD.
        BoxShape shape{};
        // --- Fundido de LOD (dither crossfade) ---
        // lod_fade < 1: viene de lod_fade_from y entra `lod` (0..1). En los
        // rigidos el nivel que sale va en los lotes de la GPU (tambien los de
        // mesh shaders) con su propio hueco (lod_fade_slot, una copia de la
        // matriz de la instancia detras de ella), y el registro de cada hueco
        // lleva la trama (VulkanRendererLightmaps). Los personajes comparten el
        // hueco de sus huesos: drawCpuActors dibuja el que sale con
        // GpuSkinnedPush::kFlagLodFadeOut. lod_fade_flip: trama invertida (un
        // fundido que volvio atras; cada nivel conserva sus pixeles).
        std::uint32_t lod_fade_from = 0;
        float lod_fade = 1.0f;
        std::uint32_t lod_fade_slot = UINT32_MAX;
        bool lod_fade_flip = false;
        // Rigido mas pequeno que el umbral en pantalla (culled_small_): la
        // camara no lo dibuja (los lotes de la GPU ya lo saltaban; esto es
        // para drawCpuActors en el modo compatible). Su sombra sigue.
        bool tiny = false;
        // Rigido que se mueve seguido (ActorMotion::mobile): su sombra del sol, con
        // las de lo animado.
        bool mobile = false;
        // Capas de render del actor (scene::Actor::layers): las sombras de
        // cada luz solo lo dibujan si comparte capa con su shadow_layers.
        std::uint32_t layers = scene::kDefaultRenderLayers;
        // Arma en primera persona de la camara de esta vista: transform ya
        // llevado al campo de vision del viewmodel; fuera de los lotes de la
        // GPU, de las sombras y de la escena de rayos (drawViewmodelActors).
        bool viewmodel = false;
        // Formas de mezcla activas: su instancia en morph_instances_ (sus
        // vertices deformados); UINT32_MAX = los del modelo.
        std::uint32_t morph = UINT32_MAX;
        // "Solo sombras" del propio actor (shadows_only lleva ademas lo que
        // la culling mask de la camara quita): una captura con otra mascara
        // (sonda con capas propias) decide con esto y con `layers`.
        bool actor_shadows_only = false;
        // Geometria virtualizada (VulkanRendererVirtual.cpp): la camara (y, aparte,
        // las cascadas del sol) dibuja sus materiales opacos cluster a cluster. Los
        // demas materiales, las luces locales y los rayos siguen con `lod`.
        bool virtual_drawn = false;
        bool virtual_shadow = false;
    };
    // Una instancia con formas de mezcla de este frame (VulkanRendererMorph.cpp).
    struct MorphInstance {
        std::uint32_t model = 0;
        const asset::ModelData* data = nullptr;
        std::uint32_t vertex_base = 0;      // primer vertice en morph_vertex_buffers_
        std::uint32_t vertex_count = 0;
        std::uint32_t weight_base = 0;      // pesos de sus destinos en morph_weight_staging_
        std::uint32_t previous_weight = 0;  // los del frame anterior
        std::uint32_t previous_rel = 0;     // sus vec4 dentro de la region de antes
        std::uint32_t previous_base = UINT32_MAX;  // primer vec4 en el buffer de huesos
        std::uint32_t targets = 0;
        // Lo mas que un vertice se sale de la malla base con los pesos de este
        // frame o los del anterior (unidades del modelo): lo que crece la esfera.
        float reach = 0.0f;
    };
    std::vector<MorphInstance> morph_instances_;
    std::vector<float> morph_weight_staging_;
    std::vector<float> morph_targets_scratch_;
    std::uint32_t morph_vertex_count_ = 0;
    std::uint32_t morph_previous_vec4_ = 0;
    // Pesos de destino de cada actor (por identidad) en el frame anterior y
    // en este (vista principal): vectores de movimiento.
    std::unordered_map<std::uint64_t, std::vector<float>> morph_last_weights_;
    std::unordered_map<std::uint64_t, std::vector<float>> morph_next_weights_;
    // Por hueco de frame: vertices por instancia (GPU: device local; sin
    // compute: visible desde la CPU) y pesos (visible desde la CPU).
    std::array<VulkanBuffer, kMaxFramesInFlight> morph_vertex_buffers_;
    std::array<VulkanBuffer, kMaxFramesInFlight> morph_weight_buffers_;
    std::array<std::uint8_t, kMaxFramesInFlight> morph_vertex_kind_{};  // 0 nada, 1 GPU, 2 CPU
    vk::raii::DescriptorPool morph_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> morph_frame_sets_;
    // Un bit por hueco de frame. morph_ready_: su buffer de vertices lleva las
    // instancias de ahora (writeMorphFrame; si no, los dibujos usan los del
    // modelo). morph_pending_: en la GPU, morph.comp de ese hueco aun sin
    // grabar (la captura de la sonda usa su propio hueco en el mismo frame).
    std::uint32_t morph_ready_ = 0;
    std::uint32_t morph_pending_ = 0;
    // El buffer de vertices de un dibujo del hueco `frame_index`: el suyo
    // deformado o el del modelo.
    void bindActorVertices(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const ActorDraw& draw,
                           const SkinnedModel& model) const;
    // G-buffer: firstInstance (su primer vec4 de posiciones de antes) y el bit
    // GpuSkinnedPush::kFlagMorphMotion de un dibujo (0 y 0 sin formas).
    std::uint32_t morphFirstInstance(std::uint32_t frame_index, const ActorDraw& draw) const;
    std::uint32_t morphMotionFlag(std::uint32_t frame_index, const ActorDraw& draw) const;
    // drawCpuActors (modo compatible): rigidos ordenados por (modelo, LOD,
    // disolucion) y sus submallas visibles, reutilizados de frame en frame.
    std::vector<std::uint32_t> cpu_rigid_order_;
    std::vector<std::uint32_t> cpu_rigid_visible_;
    std::vector<std::uint32_t> cpu_rigid_visible_first_;
    std::vector<std::uint8_t> cpu_rigid_material_done_;
    std::vector<ActorDraw> actor_draws_;
    // v42: la ficha corta de cada dibujo (paralela a actor_draws_): lo que hace
    // falta para descartarlo en una cascada, una luz, el vidrio o el agua. Un
    // ActorDraw pasa de 300 bytes, y leer los 15.000 de una ciudad en cada
    // cascada era traer varios MB de la RAM para quedarse con unos cientos.
    struct DrawLite {
        core::Vec3 center{};
        float radius = 0.0f;
        std::uint32_t layers = 0;
        std::uint32_t model = 0;
        std::uint32_t flags = 0;
    };
    static constexpr std::uint32_t kLiteCasts = 1u;         // cast_shadows
    static constexpr std::uint32_t kLiteShown = 2u;         // su opacidad deja sombra
    static constexpr std::uint32_t kLiteSolid = 4u;         // ... y corta el agua
    static constexpr std::uint32_t kLiteRigid = 8u;         // per_submesh
    static constexpr std::uint32_t kLiteShadowsOnly = 16u;
    static constexpr std::uint32_t kLiteSmooth = 32u;       // smooth_fade
    static constexpr std::uint32_t kLiteViewmodel = 64u;
    static constexpr std::uint32_t kLiteMobile = 128u;      // mobile: rigido, pero se mueve
    static DrawLite liteOf(const ActorDraw& draw) {
        return DrawLite{draw.bounds_center, draw.bounds_radius, draw.layers, draw.model,
                        (draw.cast_shadows ? kLiteCasts : 0u) | (draw.opacity <= 0.002f ? 0u : kLiteShown) |
                            (draw.opacity < 0.5f ? 0u : kLiteSolid) | (draw.per_submesh ? kLiteRigid : 0u) |
                            (draw.shadows_only ? kLiteShadowsOnly : 0u) | (draw.smooth_fade ? kLiteSmooth : 0u) |
                            (draw.viewmodel ? kLiteViewmodel : 0u) | (draw.mobile ? kLiteMobile : 0u)};
    }
    std::vector<DrawLite> draw_lites_;
    void fillDrawLites();  // todas (la lista conservada escribe solo las que cambian)
    // Los de draw_lites_ que proyectan sombra y se mueven: con esqueleto, o rigidos
    // (kLiteMobile) (gatherAnimatedCasters).
    std::vector<std::uint32_t> animated_casters_;
    void gatherAnimatedCasters();
    // Fundidos de LOD en curso (vista principal), por identidad del actor.
    struct LodFade {
        std::uint32_t from = 0;
        std::uint32_t to = 0;
        float progress = 0.0f;
        std::uint64_t frame = 0;  // ultimo frame en que se vio (los demas se borran)
        bool flip = false;        // trama invertida (ActorDraw::lod_fade_flip)
    };
    std::unordered_map<std::uint64_t, LodFade> lod_fades_;
    std::chrono::steady_clock::time_point lod_fade_clock_{};
    float lod_fade_dt_ = 0.0f;
    std::uint64_t lod_fade_frame_ = 0;
    // Material batching: los escenarios del mismo modelo y material (de
    // todos los actores) son UN lote, una sola llamada indirecta instanciada.
    struct DrawBatch {
        std::uint32_t model = 0;
        std::uint32_t group = 0;  // grupo de dibujo del modelo (su material)
        std::uint32_t first_slot = 0;
        std::uint32_t capacity = 0;
        bool mesh = false;    // por mesh shaders (gbuffer_meshlet.*): comandos en formato meshlet
        bool closed = false;  // malla cerrada: el task shader descarta por cono
        bool dissolve = false;  // algun actor del lote con opacidad por instancia < 1
        // Nivel del cluster que lo creo: de que buffer salen los indices (todos
        // los de un modelo llevan el recortado del PSX, o ninguno).
        std::uint32_t lod = 0;
        // v31-hilos: la caja en el mundo de todos sus clusteres. Entera fuera
        // de la vista, cull.comp no emite ninguno: drawGpuClusters ni lo graba.
        core::Aabb bounds{};
        bool bounded = false;
    };
    std::vector<DrawBatch> draw_batches_;
    // v42: en que orden se dibujan (por modelo y material) y cuantos huecos de
    // comando ocupan entre todos. Con la lista conservada un lote no cambia de
    // sitio (y puede haber huecos sin lote, que no estan en el orden).
    std::vector<std::uint32_t> draw_batch_order_;
    std::uint32_t draw_slot_count_ = 0;
    // v42: los lotes que toca la vista (drawGpuClusters): las dos fases del
    // culling dibujan con la misma camara, se buscan una vez.
    std::vector<std::uint32_t> shown_batches_;  // primero los de mesh shaders
    std::vector<std::vector<std::uint32_t>> shown_batch_chunks_;
    core::Mat4 shown_batches_view_{};
    std::uint64_t shown_batches_list_ = 0;  // actor_list_serial_ con que se buscaron
    std::uint64_t actor_list_serial_ = 0;   // sube con cada updateActors
    void findShownBatches();
    // Caja en el mundo de la submalla `i` del LOD que dibuja el actor (nullptr:
    // sin caja propia, vale world_box) y la de la submalla `i` de LOD0 (si no
    // se calcularon, world_box).
    const core::Aabb* submeshBox(const ActorDraw& draw, std::uint32_t i) const {
        if (!draw.per_submesh) return nullptr;
        if (draw.lod > 0) return &lod_bounds_[draw.first_lod_bounds + i];
        return draw.lod0_bounds ? &submesh_bounds_[draw.first_bounds + i] : nullptr;
    }
    const core::Aabb& lod0Box(const ActorDraw& draw, std::uint32_t i) const {
        return draw.lod0_bounds ? submesh_bounds_[draw.first_bounds + i] : draw.world_box;
    }
    // Set 3 del G-buffer con mesh shaders (comandos y contadores de cull.comp):
    // [frame * 2 + fase], se reescribe si el culling cambia de buffers.
    vk::raii::DescriptorPool mesh_draw_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> mesh_draw_sets_;
    std::vector<std::array<vk::Buffer, 2>> mesh_draw_buffers_;
    bool meshGeometryAllowed() const;
    // Lote de cada (modelo, grupo) este frame, sin tabla hash (antes, una
    // busqueda por cluster): batch_first_[modelo] es el primer hueco del
    // modelo en batch_of_group_ (UINT32_MAX = aun ninguno este frame).
    std::vector<std::uint32_t> batch_first_;
    std::vector<std::uint32_t> batch_of_group_;
public:
    // Llamadas de dibujo de los escenarios (lotes) y clusteres que agrupan.
    // Que modelos dibuja de verdad la vista principal, tras el frustum y la oclusion
    // (VulkanRendererDrawn.cpp): se pide, y unos frames despues hay respuesta. Para
    // medir: reparte los comandos de la GPU por modelo y nivel, de mas a menos.
    struct DrawnModel {
        std::uint32_t model = 0;
        std::uint32_t lod = 0;
        std::uint32_t lods = 1;
        bool mesh = false;  // por mesh shaders
        std::uint32_t objects = 0;
        std::uint32_t clusters = 0;
        std::uint64_t triangles = 0;  // (los de los comandos: un meshlet puede quitar mas)
        float nearest = 1.0e9f;
        float farthest = 0.0f;
        float radius = 0.0f;
        float reach = 1.0e9f;  // a que distancia esta lo mas cercano (nearestDistance)
        // De cada nivel: triangulos y el error que tendria a la distancia del mas
        // cercano, en pixeles (se elige el mas simple que no pasa del permitido).
        std::vector<std::pair<std::uint32_t, float>> levels;
        float allowed = 0.0f;
    };
    void requestDrawnReport() { drawn_report_state_ = 1; }
    bool drawnReport(std::vector<DrawnModel>& out);
    std::size_t shownBatches() const { return shown_batches_.size(); }  // los que toca la vista
private:
    struct DrawnBatch {
        std::uint32_t index = 0;
        std::uint32_t model = 0;
        std::uint32_t first_slot = 0;
        std::uint32_t capacity = 0;
        bool mesh = false;
    };
    void recordDrawnReport(const vk::raii::CommandBuffer& cmd);
    std::uint32_t drawn_report_state_ = 0;  // 1 = pedido, 2 = grabado
    std::uint32_t drawn_report_wait_ = 0;   // frames hasta que la GPU ha terminado
    std::vector<DrawnBatch> drawn_report_batches_;
    std::array<vk::DeviceSize, 4> drawn_report_offsets_{};
    VulkanBuffer drawn_report_buffer_;
public:
    std::uint32_t batchCount() const {
        return static_cast<std::uint32_t>(std::count_if(draw_batch_order_.begin(), draw_batch_order_.end(),
                                                        [&](std::uint32_t b) { return draw_batches_[b].capacity > 0; }));
    }
    // Llamadas de dibujo de las sombras del ultimo frame (tras juntar los
    // tramos seguidos).
    std::uint32_t shadowDrawCalls() const { return last_shadow_draw_calls_; }
    // LODs: triangulos de los escenarios con el LOD de cada uno (antes del
    // culling) y cuantos actores se dibujan con un LOD simplificado.
    std::uint64_t lodTriangles() const { return lod_triangles_; }
    // Fundidos de LOD en curso (escenario y personajes de la vista principal).
    std::size_t lodFadeCount() const { return lod_fades_.size(); }
    std::uint32_t lodActors() const { return lod_actors_; }
    // Personajes en la escena de rayos y los que se pusieron al dia en el
    // ultimo frame (los quietos y los lejanos no lo piden en todos).
    RayTracing::SkinnedStats rayTracedCharacters() const { return ray_tracing_.skinnedStats(); }
private:
    // Deteccion de movimiento (updateActors): transform y esfera de cada
    // actor el frame anterior, y las esferas (antes y despues) de lo que se
    // movio. Una cascada guardada que contiene algo que se movio se redibuja
    // ya: si no, el objeto se sombreaba a si mismo con su sombra vieja.
    // Por IDENTIDAD (scene::Actor::id; sin ella, la posicion en la lista), no
    // por indice: un actor que entra o sale (el streaming de residencia lo
    // hace sin parar) solo marca su propia esfera. Antes desplazaba a todos
    // los de detras y se redibujaban las 4 cascadas y todas las luces locales.
    // Tambien guarda sus cajas del frame: si no se movio (mismo modelo y
    // misma matriz) se copian en vez de transformarlas otra vez (escenarios
    // estaticos: buffer persistente de B4 en la CPU).
    struct ActorMotion {
        std::uint64_t id = 0;
        core::Mat4 transform = core::Mat4::identity();
        core::Mat4 to_world = core::Mat4::identity();  // transform x hueso (rigidos)
        core::Vec3 center{};
        float radius = 0.0f;
        bool cast_shadows = true;
        // Opacidad por instancia (ActorDraw::opacity): si cambia, su sombra
        // tambien (disuelta), como si se moviera.
        float opacity = 1.0f;
        bool animated = false;     // con esqueleto (no va en la cache de las cascadas)
        bool per_submesh = false;
        bool lod0_bounds = false;
        std::uint32_t lod = 0;
        std::uint32_t model = 0;  // otro modelo en el mismo sitio tambien cambia la sombra
        std::uint32_t model_revision = 0;
        std::uint32_t first_bounds = 0;      // en previous_submesh_bounds_ (frame anterior)
        std::uint32_t first_lod_bounds = 0;  // en previous_lod_bounds_
        float max_scale = 1.0f;
        core::Aabb world_box{};  // ActorDraw::world_box (cubre LOD0)
        // Capas de render (ActorDraw::layers, RM2-capas): si cambian, su sombra
        // tambien (Light.shadow_layers), como si se moviera.
        std::uint32_t layers = scene::kDefaultRenderLayers;
        // Oculto por diminuto (ActorDraw::tiny): la histeresis del frame
        // siguiente, por identidad (antes, tiny_actors_ por indice).
        bool tiny = false;
        // v42: un rigido que se mueve seguido (un coche, una puerta). En las
        // sombras del sol va con lo animado, encima de lo guardado, hasta que
        // lleva un rato quieto (movingRest): antes cada coche que pasaba
        // obligaba a rehacer las cascadas y los niveles lejanos enteros.
        bool mobile = false;
        std::uint8_t moves = 0;   // veces que se movio seguidas
        std::int8_t parks = 0;    // veces que volvio a quedarse quieto: cada una espera mas
        double moved_at = -1e9;   // la ultima (actor_clock_)
    };
    // Lo que tiene que llevar quieto para volver con lo que no se mueve (s). El
    // que arranca y para todo el rato (el trafico) cada vez tarda mas; el que
    // acaba de aparecer, poco (kJustAppeared).
    static constexpr std::int8_t kJustAppeared = -2;
    static double movingRest(std::int8_t parks) { return std::ldexp(10.0, std::clamp<int>(parks, kJustAppeared, 6)); }
    // Los que aparecen en este frame son pocos (no es una escena que carga):
    // empiezan con lo que se mueve hasta que se vea si estan quietos. El trafico
    // que nace y muere alrededor del jugador no toca asi lo guardado.
    bool entering_few_ = false;
    double actor_clock_ = 0.0;  // segundos desde que existe el renderizador
    bool moving_shadows_ = true;
    // Identidad de un actor sin id: su indice con el bit alto (no choca con
    // los id de las entidades, que caben en 32 bits).
    static constexpr std::uint64_t kIndexIdentity = 1ull << 63;
    std::vector<ActorMotion> previous_actor_motion_;  // los del frame anterior, en su orden
    std::vector<ActorMotion> actor_motion_;           // los de este frame
    std::vector<std::uint8_t> previous_motion_matched_;
    // id -> indice en previous_actor_motion_: solo se construye si el orden
    // cambio (lo normal es encontrarlo en el siguiente hueco).
    std::unordered_map<std::uint64_t, std::uint32_t> previous_motion_lookup_;
    bool previous_motion_lookup_ready_ = false;
    std::vector<core::Aabb> previous_submesh_bounds_;
    std::vector<core::Aabb> previous_lod_bounds_;
    // Las vistas secundarias (segunda vista del editor, Render Textures) no
    // tocan el registro: sus cajas de la vista principal se guardan aparte
    // mientras tanto.
    bool actor_motion_view_ = true;  // esta llamada a updateActors es de la vista principal
    bool actor_boxes_stashed_ = false;
    std::vector<core::Aabb> stashed_submesh_bounds_;
    std::vector<core::Aabb> stashed_lod_bounds_;
    // Revision de cada modelo en la GPU (sube al reemplazarlo o sacarlo): las
    // cajas guardadas de otra version no valen.
    std::vector<std::uint32_t> model_revision_;
    std::uint32_t model_revision_counter_ = 0;
    // v42: sube al editar un material en vivo (updateModelMaterial): los lotes
    // de sus objetos pueden ser otros (relieve, shader propio, sin meshlets).
    std::vector<std::uint32_t> model_material_revision_;
    std::uint32_t modelRevision(std::uint32_t index) const {
        return index < model_revision_.size() ? model_revision_[index] : 0u;
    }
    void bumpModelRevision(std::uint32_t index) {
        if (model_revision_.size() <= index) model_revision_.resize(index + 1, 0u);
        model_revision_[index] = ++model_revision_counter_;
    }
    std::vector<core::Aabb> lod_bounds_;
    // Estadisticas de LOD del ultimo frame: triangulos de los escenarios con
    // el LOD elegido (sin culling) y cuantos actores usan un LOD > 0.
    std::uint64_t lod_triangles_ = 0;
    std::uint32_t lod_actors_ = 0;
    // A que distancia esta lo mas cercano de un objeto (como poco): la de su esfera
    // o la de su caja, la que sea mas. Con la esfera sola, al lado de un edificio
    // alto o encima de un trozo de terreno la camara estaba "dentro" y se dibujaban
    // enteros siempre.
    static float nearestDistance(const core::Vec3& center, float radius, BoxShape shape, const core::Vec3& from) {
        const core::Vec3 d = center - from;
        const float unit = radius * (1.0f / 65535.0f);
        const core::Vec3 out{std::max(std::abs(d.x) - unit * static_cast<float>(shape.x), 0.0f),
                             std::max(std::abs(d.y) - unit * static_cast<float>(shape.y), 0.0f),
                             std::max(std::abs(d.z) - unit * static_cast<float>(shape.z), 0.0f)};
        return std::max(core::length(d) - radius, core::length(out));
    }
    // Nivel para un actor rigido: el mas simple cuyo error proyectado no pasa
    // de post_.lod_pixel_error pixeles (pixel_limit > 0: ese error en su lugar).
    // current: el nivel que llevaba el frame anterior (vista principal; mas
    // que los LODs del modelo = ninguno): con histeresis (kLodHysteresis).
    std::uint32_t chooseLod(const SkinnedModel& model, const core::Mat4& to_world, const core::Vec3& center,
                            float radius, const core::Vec3& camera_position, float pixels_per_unit,
                            float pixel_limit = 0.0f, std::uint32_t current = UINT32_MAX, BoxShape shape = {}) const;
    // La misma cuenta con la escala mayor del objeto ya sabida.
    std::uint32_t chooseLodScaled(const SkinnedModel& model, float scale, const core::Vec3& center, float radius,
                                  const core::Vec3& camera_position, float pixels_per_unit, float pixel_limit,
                                  std::uint32_t current, BoxShape shape = {}) const;
    // Si la sombra de un animado puede caer en el tramo de profundidad que
    // cubre la cascada `cascade` (ver shadow_view_*).
    bool animatedShadowInCascade(const core::Vec3& center, float radius, std::uint32_t cascade) const;
    bool animatedShadowInCascade(const ActorDraw& draw, std::uint32_t cascade) const {
        return animatedShadowInCascade(draw.bounds_center, draw.bounds_radius, cascade);
    }
    // Un animado cuya sombra cae mas alla de las cascadas (y se veria en un
    // mapa con texeles de `texel` metros).
    bool animatedShadowFar(const core::Vec3& center, float radius, float texel) const;
    std::vector<core::Vec4> moved_spheres_;  // xyz = centro, w = radio
    std::vector<bool> moved_sphere_animated_;  // la de moved_spheres_ es de un actor con esqueleto
    // Entro o salio algun actor que proyecta sombra (sus esferas ya estan en
    // moved_spheres_): la oclusion del cielo se rehace.
    bool actor_set_changed_ = true;
    // Cambio casi todo (otra escena, origen movido): las cascadas y las luces
    // locales se redibujan enteras, como antes con cualquier cambio.
    bool actor_set_reset_ = true;
    // Rejilla (XZ) de los actores para las luces locales: cada luz mira solo
    // las celdas que alcanza en vez de todos los actores (luces x N). Se
    // construye al pedirla, una vez por updateActors.
    static constexpr float kActorGridCell = 8.0f;
    static constexpr std::uint32_t kActorGridBuckets = 4096;  // potencia de 2
    bool actor_grid_ready_ = false;
    float actor_grid_margin_ = 0.0f;                // radio mayor de lo que esta en la rejilla
    std::vector<std::uint32_t> actor_grid_start_;   // kActorGridBuckets + 1
    std::vector<std::uint32_t> actor_grid_items_;   // indices en actor_draws_
    std::vector<std::uint32_t> actor_grid_large_;   // los que no caben en una celda (se miran siempre)
    std::vector<std::uint32_t> actor_grid_query_;   // resultado de la ultima consulta
    void buildActorGrid();
    // Indices (ordenados) de actor_draws_ cuya esfera puede tocar la de la luz.
    const std::vector<std::uint32_t>& actorsNear(const core::Vec3& position, float range);
    std::vector<core::Aabb> submesh_bounds_;
    // Culling en GPU de los clusteres de escenario.
    GpuCulling gpu_culling_{};
    // --- Geometria virtualizada (VulkanRendererVirtual.cpp) ---
    VirtualGeometry virtual_geometry_;
    int virtual_override_ = -1;
    float virtual_error_override_ = 0.0f;
    // Lo que se sabe de cada modelo (mismos indices que skinned_models_).
    struct VirtualModel {
        bool known = false;          // ya mirado con `revision`
        std::uint32_t revision = 0;  // modelRevision()
        std::vector<std::uint8_t> opaque;   // por material: podia entrar al mirarlo
        std::weak_ptr<VulkanBuffer> vertices;  // los del modelo al mirarlo
        std::vector<std::uint32_t> used;    // materiales de sus submallas
        bool wanted = false;                // por pedir, a partir de `since`
        std::chrono::steady_clock::time_point since{};
        std::shared_ptr<VirtualMeshRequest> request;
        std::shared_ptr<VirtualModelSet> set;
        // De este frame: que materiales van asi (los de la jerarquia y los del modelo).
        std::vector<std::uint8_t> drawn;
        std::vector<std::uint8_t> by_material;
        bool any = false;
        bool all = false;  // todos los que usa: el camino de siempre no tiene nada que hacer
    };
    std::vector<VirtualModel> virtual_models_;
    std::vector<VirtualGeometry::Instance> virtual_instances_;  // los de actor_draws_ con virtual_drawn
    std::vector<std::uint32_t> virtual_shadow_scratch_;
    core::Vec3 virtual_lod_camera_{};  // VR: la cabeza (los dos ojos, el mismo detalle)
    float camera_near_any_ = 0.1f;     // plano cercano de la vista que se graba (tambien aisladas)
    // La camara con que se hizo la piramide Hi-Z que hay (vista principal).
    core::Mat4 hiz_view_projection_ = core::Mat4::identity();
    bool hiz_ready_ = false;
    VirtualGeometry::Stats virtual_view_stats_{};
    float virtualPixelError() const;
    // El material se puede dibujar asi (opaco, con el shader estandar y sin teselar).
    bool virtualMaterial(const SkinnedModel::Material& material) const;
    // En serie, al empezar updateActors: pide las jerarquias que faltan, recoge las que
    // ya estan y decide que materiales de cada modelo van asi este frame.
    void updateVirtualModels(const scene::Scene& scene);
    void examineVirtualModel(std::uint32_t index);
    void dropVirtualModel(VirtualModel& state);
    void releaseVirtualModels();
    bool virtualModel(std::uint32_t model) const { return model < virtual_models_.size() && virtual_models_[model].any; }
    bool virtualMaterialOf(std::uint32_t model, std::uint32_t material) const {
        const std::vector<std::uint8_t>& list = virtual_models_[model].by_material;
        return material < list.size() && list[material] != 0;
    }
    // Los actores de actor_draws_ que van asi, con sus matrices de este frame.
    void collectVirtualDraws();
    bool prepareVirtualView(std::uint32_t frame_index, bool occlusion);
    void drawVirtualGeometry(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, std::uint32_t phase);
    // Los de virtual_shadow_scratch_ en una cascada (o nivel lejano) del sol.
    void recordVirtualShadows(const vk::raii::CommandBuffer& cmd, const core::Mat4& light_view_projection,
                              float texel_world_size);
    // La matriz con que las pasadas de comprobacion (picking, contornos) dibujan un actor
    // sobre la profundidad del G-buffer: la malla de alli no es la suya, asi que se acerca
    // a la camara lo que las dos pueden separarse.
    core::Mat4 depthTestTransform(const ActorDraw& draw) const;
    GpuProfiler gpu_profiler_{};
    bool gpu_detail_ = false;
    // Un tramo de dentro de un pase: marca de diagnostico y, con setGpuDetail, su tiempo.
    void markDetail(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const char* name);
    double fence_wait_total_ms_ = 0.0;
    double gpu_total_ms_ = 0.0;
    std::uint32_t shadow_draw_calls_ = 0;
    std::uint32_t last_shadow_draw_calls_ = 0;
    std::array<double, 3> world_origin_{0.0, 0.0, 0.0};
    OverlayCallback overlay_;
    OverlayGeometry overlay_geometry_;
    OverlayGeometry debug_geometry_;   // Debug.draw* de los scripts
    OverlayPass overlay_pass_{};
    // Debug.draw* en su propio pase (sus buffers, su grosor y su ocultacion),
    // tras los gizmos del editor en la vista de Escena con Play.
    OverlayPass debug_overlay_pass_{};
    WorldUiPass world_ui_pass_{};
    // Texturas de la interfaz.
    std::unordered_map<std::uint32_t, VulkanTexture> ui_textures_;
    std::uint32_t next_ui_texture_ = 1;
    // Imagenes de las vistas del editor (copias del resultado de cada frame).
    std::array<VulkanImage, kViewSlots> view_images_{};
    std::uint32_t view_slot_ = 0;
    // Alguien (el visor del editor, por ImGui) muestra las imagenes de vista.
    // Si nadie las pidio (el juego exportado), la copia de cada frame sobra.
    // (El espejo de VR la sigue haciendo siempre.)
    mutable bool view_images_used_ = false;
    void recordViewCopy(const vk::raii::CommandBuffer& cmd);
    void recordRenderTextureCopy(const vk::raii::CommandBuffer& cmd);
    SceneDrawMode scene_draw_mode_ = SceneDrawMode::Lit;
    // El de este dibujo: el elegido en la vista Escena; si no, Lit.
    SceneDrawMode drawModeNow() const {
        return editor_helpers_ && !capturing_ && render_texture_target_ < 0 && xr_eye_target_ < 0 ? scene_draw_mode_
                                                                                                     : SceneDrawMode::Lit;
    }
    bool wire_gbuffer_ = false;                              // G-buffer en lineas (Wireframe)
    const vk::raii::Pipeline* mesh_pipeline_override_ = nullptr;  // pasada de lineas encima
    // Material con relieve teselado que la GPU puede teselar.
    bool tessellatedMaterial(const SkinnedModel::Material& material) const {
        return !psx() && skinned_pass_.tessellationEnabled() &&
               (material.shader_flags & GpuSkinnedPush::kFlagTessellation) != 0;
    }
    const vk::raii::Pipeline& meshGeometryPipeline() const {
        if (mesh_pipeline_override_ != nullptr) return *mesh_pipeline_override_;
        return wire_gbuffer_     ? skinned_pass_.geometryWirePipeline()
               : mobile_level_ == 0 ? skinned_pass_.geometryLitePipeline()
                                    : skinned_pass_.geometryPipeline();
    }
    void recordWireOverlayPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    struct RenderTextureSlot {
        VulkanImage image;            // vista sRGB: la leen los materiales
        vk::raii::ImageView ui_view{nullptr};  // vista UNORM: la interfaz (ya con gamma)
        bool alive = false;
    };
    std::vector<std::unique_ptr<RenderTextureSlot>> render_textures_;
    // Imagenes de Render Textures rehechas (otro tamano) o borradas: la
    // interfaz de este frame y los frames en vuelo aun pueden leerlas, asi
    // que se destruyen unos frames despues (como los modelos retirados).
    struct RetiredRenderTexture {
        VulkanImage image;
        vk::raii::ImageView ui_view{nullptr};
        std::uint32_t frames_left = 0;
    };
    std::vector<RetiredRenderTexture> retired_render_textures_;
    void retireRenderTextureImage(RenderTextureSlot& slot);
    // Video: subidas y planos de camara (VideoTextures.h).
    VideoTextures video_textures_;
    bool video_planes_enabled_ = true;
    VideoTarget videoTarget(std::int32_t id) const;
    void recordVideoUploads(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordVideoPlanes(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    std::int32_t render_texture_target_ = -1;  // drawFrame dibuja para esta textura
    // VR: drawFrame dibuja para el ojo xr_eye_target_ (0/1) y copia a esa imagen
    // de la swapchain de OpenXR (pasando por xr_staging_, del tamano del ojo).
    xr::XrSystem xr_;
    std::string xr_app_name_ = "Cramion";
    int xr_runtime_choice_ = 0;
    // FSR 3.1 y DLSS 4: sus contextos se rehacen con los destinos (otro
    // tamano, otro escalador). Vectores de movimiento completos (con el cielo)
    // a la resolucion interna.
    Fsr3Upscaler fsr3_;
    DlssUpscaler dlss_;
    std::string upscaler_status_;
    bool vendor_upscaler_ = false;
    vk::Extent2D vendor_output_{};  // pantalla con la que se creo el contexto
    vk::Extent2D dlss_render_{};    // resolucion interna maxima de la feature de DLSS
    UpscaleQuality dlss_quality_ = UpscaleQuality::Native;  // la calidad del usuario al crearla
    // Frames seguidos en que el SDK no escribio la salida (los hace el TAA):
    // a los 3 se deja el TAA hasta rehacer los destinos.
    std::uint32_t vendor_failed_frames_ = 0;
    bool vendor_reset_pending_ = false;  // el siguiente frame del SDK, sin su historia
    VulkanImage upscaler_motion_{};
    FullscreenPass upscaler_motion_pass_{};
    std::vector<vk::raii::DescriptorSet> upscaler_motion_sets_;
    // Mascara reactiva de FSR 3 (resolucion interna, R8): el alfa de la
    // imagen HDR (la opacidad de los transparentes). El TAA lo lee directo.
    VulkanImage upscaler_reactive_{};
    FullscreenPass upscaler_reactive_pass_{};
    std::vector<vk::raii::DescriptorSet> upscaler_reactive_sets_;
    float taa_frame_weight_ = 0.12f;
    float taa_reactive_weight_ = 0.5f;
    float taa_reactive_strength_ = 1.0f;
    float camera_near_ = 0.1f;
    float camera_far_ = 1000.0f;
    float camera_fov_ = 1.2f;
    void configureVendorUpscaler();
    // false si el SDK no escribio la salida: la deja como destino de color
    // para el TAA del motor (recordUpscalePass).
    bool recordVendorUpscale(const vk::raii::CommandBuffer& cmd);
    void vendorUpscaleFailed(const std::string& reason);
    int xr_eye_target_ = -1;
    VkImage xr_target_image_ = VK_NULL_HANDLE;
    // Una camara: la misma imagen tambien al otro ojo.
    VkImage xr_mono_second_image_ = VK_NULL_HANDLE;
    // xr_view_frame_: este drawFrame es una vista del casco (la principal); en
    // estereo, del ojo xr_view_eye_. xr_views_active_: se dibujaron las del
    // casco este frame (la ventana solo enseña la ultima, como espejo).
    bool xr_view_frame_ = false;
    bool xr_stereo_view_ = false;
    int xr_view_eye_ = 0;
    bool xr_views_active_ = false;
    bool xr_eye_recorded_ = false;  // el drawFrame del ojo llego a grabarse
    // El segundo ojo del frame: reutiliza sombras, cielo, simulaciones,
    // exposicion y el tiempo del primero.
    bool xrSecondEye() const { return xr_view_frame_ && xr_stereo_view_ && xr_view_eye_ == 1; }
    // Hay vistas de casco (de verdad o emuladas): la ventana es su espejo.
    bool stereo_emulation_ = false;
    bool xrViewsMode() const { return xr_.running() || stereo_emulation_; }
    void renderStereoViews(const scene::Scene& scene, const std::array<scene::Camera, 2>& eyes,
                           const scene::Camera& center, bool headset);
    // Las cascadas de sombra y las luces locales, de la camara que cubre los
    // dos ojos (no de cada ojo).
    const scene::Camera* shadow_camera_override_ = nullptr;
    // Estado temporal del ojo derecho (el FSceneViewState de cada ojo en
    // Unreal): sus historias del TAA y de la GI y su vista-proyeccion
    // anterior. Mientras se dibuja el ojo derecho esta cambiado con el de los
    // miembros (swapEyeState) y se usan los descriptor sets del ojo 1.
    struct XrEyeState {
        VulkanImage taa_history;
        VulkanImage gi_history;
        VulkanImage gi_moments_history;
        // Filtros de las sombras y los reflejos por rayos.
        VulkanImage rt_shadow_history;
        VulkanImage rt_shadow_depth_history;
        VulkanImage rt_reflection_history;
        VulkanImage rt_reflection_moments_history;
        bool taa_valid = false;
        bool gi_valid = false;
        bool rt_shadow_valid = false;
        bool rt_reflection_valid = false;
        core::Mat4 motion_view_projection = core::Mat4::identity();
    };
    XrEyeState xr_eye1_;
    bool eye_state_swapped_ = false;
    void swapEyeState();
    bool xrEyeStateReady() const;
    std::uint32_t eyeSet() const { return eye_state_swapped_ ? 1u : 0u; }
    void createXrEyeTargets(vk::Extent2D render, vk::Extent2D output);
    // La vista-proyeccion anterior de ESTA vista (los filtros temporales de la
    // GI y del SSR reproyectan su historia con ella). previous_view_projection_
    // es la de la ultima vista dibujada (la imagen HDR anterior es de esa).
    core::Mat4 history_view_projection_ = core::Mat4::identity();
    // Numero de frame para el ruido que el TAA promedia: el mismo en los dos ojos.
    std::uint64_t noise_frame_ = 0;
    // VR estereo con FSR 3 / DLSS elegidos: se escala con el TAA del motor
    // (su historia es por ojo; la de los SDK, de una sola vista).
    bool xr_forced_taa_ = false;
    bool mirror_only_ = false;  // este frame de la ventana solo copia la imagen del casco
    std::chrono::steady_clock::time_point last_xr_view_time_{};
    // De que ojo son los tiempos de GPU que guarda cada hueco de frame (-1:
    // de otra vista). El presupuesto en VR suma los dos ojos del mismo frame
    // (el primero lleva sombras y cielo); el espejo de la ventana no mide.
    std::array<int, kMaxFramesInFlight> slot_xr_eye_{-1, -1, -1};
    float xr_right_eye_gpu_ms_ = 0.0f;
    bool xr_budget_applied_ = false;
    float frame_rate_cap_ = 0.0f;  // setFrameRateCap
    float desktopTargetFps() const {
        return frame_rate_cap_ > 0.0f ? std::min(user_graphics_.target_fps, frame_rate_cap_) : user_graphics_.target_fps;
    }
    // Con el casco en marcha la escena se dibuja al tamano de su ojo (no al de
    // la ventana): applyPendingResize lo cambia.
    vk::Extent2D xr_output_extent_{0, 0};
    bool xr_copied_ = false;
    std::array<VulkanImage, 2> xr_staging_{};
    void createXrStaging();
    void recordXrEyeCopy(const vk::raii::CommandBuffer& cmd);
    void clearXrImage(VkImage image);
    const scene::Camera* camera_override_ = nullptr;
    std::uint64_t render_texture_generation_ = 0;
    std::uint64_t render_texture_copies_ = 0;  // recordRenderTextureCopy grabadas (renderToTexture)
    std::uint32_t render_texture_draws_ = 0;
    std::uint32_t render_texture_draw_count_ = 0;
    std::chrono::steady_clock::time_point render_texture_second_{};
    bool renderTextureValid(std::int32_t id) const;
    void createRenderTextureImage(RenderTextureSlot& slot, std::uint32_t width, std::uint32_t height);
    // Los huecos de material que leen `id` (o todos con -1) apuntan a su imagen.
    void bindRenderTextures(std::uint32_t model);
    void rebindRenderTexture(std::int32_t id);
    // Picking por ID.
    VulkanImage pick_ids_{};
    std::vector<VulkanBuffer> pick_buffers_;  // 4 bytes por frame en vuelo (lectura en la CPU)
    std::array<bool, kMaxFramesInFlight> pick_in_flight_{};
    std::array<PickResult, kMaxFramesInFlight> pick_requests_{};
    bool pick_requested_ = false;
    PickResult pick_request_{};
    std::optional<PickResult> pick_result_;
    TerrainPass terrain_pass_{};
    VoxelPass voxel_pass_{};
    bool voxel_tess_enabled_ = true;  // TESELADO (setVoxelTessellation)
    float voxel_tess_distance_ = 24.0f;
    float voxel_tess_depth_ = 0.1f;
    float voxel_tess_density_ = 16.0f;
    FoliagePass foliage_pass_{};
    FluidPass fluid_pass_{};
    VfxPass vfx_pass_{};
    WaterPass water_pass_{};
    WaterSight water_sight_{};       // se ve agua en este cuadro? (v4.2)
    bool water_sight_on_ = true;     // setWaterSight
    float lod_pixel_error_ = -1.0f;  // setLodPixelError
    bool water_sighted_ = false;     // este cuadro lo decide la GPU
    WaterSight::Places water_places_;
    core::Vec3 camera_position_{};
    bool camera_orthographic_ = false;  // la de camera_position_ (VoxelPass::setFaceCulling)
    ParticleDrawList particles_;
    ParticlePass particle_pass_{};
    SpriteDrawList sprites_;
    SpritePass sprite_pass_{};
    FireVolumes fire_volumes_{};   // fuego y humo simulados (no en el modo compatible)
    float fire_nearest_ = -1.0f;   // m: lo mas cerca que hay fuego en esta vista (< 0 = no hay)
    int fire_quality_ = -1;        // setFireQuality
    FirePass fire_pass_{};
    FireLighting fire_lighting_{};  // sol y cielo de este frame (updateUniforms)
    PrecipitationSettings precipitation_{};
    PrecipitationPass precipitation_pass_{};
    WeaponTrailPass weapon_trail_pass_{};
    std::vector<WeaponTrailVertex> weapon_trails_;
    float weapon_trail_seconds_ = 0.0f;  // reloj de su ruido
    bool weapon_trails_drawn_ = false;  // esta vista las pinta (la distorsion va despues)
    core::Vec3 precipitation_light_{0.5f, 0.5f, 0.5f};  // luz de las gotas (de las luces del frame)
    std::vector<PrecipitationFrame::Lamp> precipitation_lamps_;  // ... y las locales mas cercanas
    core::Vec3 vfx_ambient_light_{0.3f, 0.3f, 0.3f};    // la misma sin el sol (VFX "lit": el sol va aparte)
    core::Mat4 camera_view_ = core::Mat4::identity();
    // Post-proceso y efectos de pantalla (unica fuente de verdad).
    PostProcessSettings post_{};
    AccessibilityFilter accessibility_{};
    // Contorno de seleccion: actores (de la escena) y sus recursos.
    std::vector<std::uint32_t> outlined_actors_;
    VulkanImage outline_mask_{};  // R = silueta entera, G = parte visible
    FullscreenPass outline_pass_{};
    std::vector<vk::raii::DescriptorSet> outline_sets_;
    // Contornos de juego (RM-capas): lo pedido, su mascara (R = estilo de la
    // silueta, G = estilo de lo visible) y su composicion.
    scene::GameOutlines game_outlines_;
    FullscreenPass game_outline_pass_{};
    std::vector<vk::raii::DescriptorSet> game_outline_sets_;
    // Capas y viewmodel (RM-capas), de updateActors para esta vista.
    std::uint32_t sun_shadow_layers_ = scene::kAllRenderLayers;
    std::uint32_t cascade_shadow_layers_ = scene::kAllRenderLayers;  // con las que se dibujaron las cascadas
    std::uint32_t viewmodel_draws_ = 0;
    float viewmodel_depth_range_ = 0.02f;
    bool dlss_reactive_mask_ = true;
    // RM2-capas. view_layers_: la culling mask de la vista que se dibuja
    // (updateActors la pone con la de su camara; las capturas de sondas, con
    // la suya). actor_view_layers_: con la que updateActors marco shadows_only.
    // layer_override_: una captura con otra mascara que la de los actores: el
    // escenario no va por los lotes de la GPU (estan hechos con la de la
    // camara) sino por drawCpuActors, que decide por capas.
    std::uint32_t view_layers_ = scene::kAllRenderLayers;
    std::uint32_t actor_view_layers_ = scene::kAllRenderLayers;
    bool layer_override_ = false;
    std::uint32_t voxel_layers_ = scene::kDefaultRenderLayers;
    std::uint32_t foliage_layers_ = scene::kDefaultRenderLayers;
    // Lo que pide la escena (setFoliageSettings) y las opciones del jugador
    // para la sombra de los arboles (setFoliageShadowOptions).
    FoliageSettings foliage_settings_wanted_{};
    bool foliage_shadows_ = true;
    int foliage_shadow_lod_ = 0;
    void applyFoliageShadowOptions() {
        FoliageSettings s = foliage_settings_wanted_;
        if (!foliage_shadows_) {
            s.cast_shadows = false;
        } else {
            // Hasta el alcance de las sombras del sol (con su margen), no mas:
            // sigue a Graphics.set("shadow_distance") (esto se llama cada frame).
            s.shadow_distance = scene::foliageShadowDistance(s.shadow_distance, s.lod2_distance, s.max_distance,
                                                             foliage_shadow_lod_,
                                                             cascades_.shadowDistance() * scene::kFoliageShadowReach);
        }
        foliage_pass_.setSettings(s);
        foliage_pass_.setShadowReach(foliageShadowReach());
    }
    // Hasta donde llega en los mapas la sombra de los arboles: con lista propia
    // por mapa y sombras lejanas, todo lo que cubren las cascadas; si no, lo que
    // diga su Foliage (shadow_distance).
    float foliageShadowReach() const {
        return foliage_pass_.shadowViewsSupported() && far_level_count_ > 0 ? cascades_.shadowDistance()
                                                                            : foliage_pass_.settings().shadow_distance;
    }
    // Sombra del arma en primera persona (CameraViewmodel::casts_shadows):
    // copias de sus actores con el transform real (solo sombras), que
    // recordActorShadows dibuja ademas de actor_draws_.
    std::vector<ActorDraw> viewmodel_shadow_draws_;
    std::vector<core::Vec4> viewmodel_shadow_spheres_;  // las del frame anterior (redibujan las luces locales)
    // Sombras por rayos con capas (scene::rtInstanceMask): las mascaras del sol
    // y de las locales de este frame, y que luces del UBO tienen capas propias
    // (bit i = puntual i / foco i): sus rayos no ven lo que quitan.
    scene::RtShadowLayers rt_shadow_layers_{};
    std::uint32_t rt_layer_points_ = 0;
    std::uint32_t rt_layer_spots_ = 0;
    std::uint64_t rt_tree_layer_key_ = 0;  // capas con las que se eligieron los arboles de la TLAS
    // Bloques (1) y vegetacion (2) en las capas con sombra del sol con que se
    // dibujaron las cascadas; capas del terreno (TerrainPass::layersRevision)
    // y de los bloques con que se dibujaron los mapas de las luces locales.
    std::uint32_t cascade_layer_casters_ = 3u;
    std::uint64_t local_shadow_layer_key_ = scene::kDefaultRenderLayers;
    // Uniform buffers de la composicion (GpuCompositeSettings), uno por frame.
    std::vector<VulkanBuffer> composite_buffers_;
    std::uint64_t scene_image_generation_ = 0;
    // v42: quien puede dejar sombra en un mapa del sol (o en el de la lluvia), en
    // el orden de actor_draws_: lo que pasa todos los descartes por su esfera,
    // buscado entre hilos en draw_lites_ (shadowCasters).
    std::vector<std::uint32_t> shadow_casters_;
    std::vector<std::vector<std::uint32_t>> shadow_caster_chunks_;
    std::vector<GpuCluster> gpu_clusters_;
    std::uint32_t gpu_visible_submeshes_ = 0;
    // Vidrio: la piramide Hi-Z de este frame (construida con esta camara)
    // esta lista para probarlo, y su lista de cajas (reutilizada).
    bool glass_occlusion_ready_ = false;
    std::vector<GpuGlassItem> glass_items_;
    std::uint32_t occluded_submeshes_ = 0;
    core::Mat4 camera_view_projection_ = core::Mat4::identity();
    core::Mat4 camera_projection_ = core::Mat4::identity();  // sin jitter (profundidad lineal)
    // La del frame anterior, para reproyectar su imagen en el SSGI.
    core::Mat4 previous_view_projection_ = core::Mat4::identity();
    // La historia HDR (ssr_pyramids_) contiene un frame anterior valido (no
    // justo tras crearla)...
    bool scene_history_valid_ = false;
    // ...salvo que el ultimo frame no la guardara (nada la leia: reflejos y GI
    // de pantalla apagados, sin rayos). Entonces es vieja y no se lee.
    bool scene_history_stale_ = false;
    // El ultimo frame tambien rehizo sus mips (solo con el SSR): si no, el SSR
    // solo puede leer su nivel 0.
    bool scene_history_mips_ = false;
    bool ssr_history_ready_ = false;
    // gi_history_ tiene la luz rebotada filtrada del frame anterior.
    bool gi_filter_history_valid_ = false;

    // --- Sonda de reflexion ---
    // Se esta dibujando una cara de la sonda (no un frame para la pantalla).
    bool capturing_ = false;
    // Cara que toca capturar (-1 = ninguna captura en curso).
    int probe_face_ = -1;
    // La ultima cara se envio y falta recogerla (finishProbeCapture), y en
    // que cubo se escribio.
    bool probe_finish_pending_ = false;
    std::uint32_t probe_finish_cube_ = 0;
    // Donde y con que sol se hace la captura en curso...
    core::Vec3 probe_capture_position_{};
    core::Vec3 probe_capture_sun_{0.0f, 1.0f, 0.0f};
    // ...y los de la ultima terminada.
    core::Vec3 probe_position_{};
    core::Vec3 probe_sun_{0.0f, 1.0f, 0.0f};
    bool probe_ready_ = false;
    bool probe_enabled_ = true;
    // Cubo con la ultima captura y centro de cada cubo. Al terminar una
    // captura, la iluminacion pasa del cubo anterior al nuevo en
    // kProbeFadeSeconds (probe_fade_ de 0 a 1), sin saltos.
    std::uint32_t probe_cube_ = 0;
    std::array<core::Vec3, ReflectionProbe::kCubeCount> probe_centers_{};
    float probe_fade_ = 1.0f;
    // Firma de la luz de la captura en curso y de la ultima terminada.
    std::vector<float> probe_capture_signature_;
    std::vector<float> probe_signature_;
    // Primer frame en el que se puede capturar otra cara (reparto del coste).
    std::uint64_t probe_next_face_frame_ = 0;
    // Posicion de la camara la vez anterior, para saber si va despacio, y
    // cuando fue (su propio reloj: la otra vista del editor pone a 0 el del
    // frame y la camara parecia parada).
    core::Vec3 probe_last_camera_{};
    std::chrono::steady_clock::time_point probe_last_time_{};
    // CVars render.probe.* y segundos desde que empezo la ultima captura.
    ReflectionProbeLimits probe_limits_{};
    float probe_since_capture_ = 0.0f;
    // Lo que ve cada cubo (distancias a baja resolucion, en la CPU): si la
    // camara se va a donde su sonda no ve (otra habitacion), se recaptura
    // enseguida aunque no se pare...
    std::array<std::vector<float>, ReflectionProbe::kCubeCount> probe_distances_{};
    // ...y si no se puede (ni volver al otro cubo), ese cubo pierde la
    // confianza (0..1, en kProbeTrustSeconds): su luz y sus reflejos eran los
    // de otro sitio. Los pesos de los cubos (iluminacion y GI) van
    // multiplicados por ella; lo que falta lo pone el cielo, como sin sonda.
    std::array<float, ReflectionProbe::kCubeCount> probe_trust_{1.0f, 1.0f};
    // Con que sol y que luz se capturo cada cubo: el anterior se recupera sin
    // capturar si la camara vuelve a su lado y la luz es la misma.
    std::array<core::Vec3, ReflectionProbe::kCubeCount> probe_cube_sun_{};
    std::array<std::vector<float>, ReflectionProbe::kCubeCount> probe_cube_signature_{};
    // Segundos seguidos con la camara despacio (pararse, no darse la vuelta)
    // y quieta de verdad (recaptura entre dos cubos).
    float probe_slow_seconds_ = 0.0f;
    float probe_still_seconds_ = 0.0f;
    // Donde se volvio al otro cubo porque el actual perdio la camara: cerca
    // de alli no se vuelve atras solo por estar mas cerca (iba y venia).
    core::Vec3 probe_lost_swap_position_{};
    bool probe_lost_swap_valid_ = false;
    // La luz cambio durante la captura en curso (sus caras mezclan dos luces),
    // esta ya se empezo otra vez por eso, y la ultima terminada salio mezclada
    // (una luz que parpadea: no se repite).
    bool probe_capture_mixed_ = false;
    bool probe_capture_restarted_ = false;
    bool probe_last_capture_mixed_ = false;

    // Llama a `draw(submesh_index)` con las submallas opacas del actor que
    // tocan el volumen. Devuelve cuantas.
    template <typename Draw>
    std::uint32_t forEachVisibleSubmesh(const ActorDraw& actor, const core::Frustum& frustum,
                                        Draw&& draw) const;

    // Estadisticas del ultimo frame: submallas dibujadas en el G-buffer y en
    // todas las pasadas de sombra, y el total que habria sin culling.
    std::uint32_t visible_submeshes_ = 0;
    std::uint32_t shadow_submeshes_ = 0;
    std::uint32_t total_submeshes_ = 0;
    std::vector<core::Mat4> bone_staging_;

    // Storage buffers de huesos, uno por frame en vuelo. Crecen segun haga
    // falta: no hay un maximo de huesos fijado de antemano.
    std::vector<VulkanBuffer> bone_buffers_;
    FrameTimings frame_timings_{};
    // Marca del perfilador de GPU que ademas apunta el tiempo de CPU del pase.
    void markPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const char* name);
    std::chrono::steady_clock::time_point pass_start_{};
    // Propiedades de los materiales con shader propio: 8 vec4 por material
    // dibujado, por frame en vuelo (set 0, binding 5). Se vacia al esperar la
    // fence del frame.
    static constexpr std::uint32_t kMaxSurfaceParamBlocks = 2048;
    std::vector<VulkanBuffer> surface_param_buffers_;
    std::vector<std::uint32_t> surface_param_used_;
    // Pipelines de los shaders de superficie del usuario (por id).
    std::vector<vk::raii::Pipeline> surface_pipelines_;
    // Por id: dominio transparente (su pipeline es de la pasada del vidrio, no
    // del G-buffer) y sombra con vertex() (cascadas y luces locales; nulas =
    // la estandar).
    std::vector<std::uint8_t> surface_transparent_;
    std::vector<std::array<vk::raii::Pipeline, 2>> surface_shadow_pipelines_;
    std::shared_ptr<SurfaceShaderBuilder> surface_builder_;
    // Por id: su version para el pipeline PSX, que se crea al usarla (hace falta
    // guardar su codigo), y la que toca a esta vista.
    struct PsxSurface {
        std::vector<std::uint32_t> vertex;    // SPIR-V
        std::vector<std::uint32_t> fragment;  // SPIR-V
        bool transparent = false;
        bool tried = false;
        vk::raii::Pipeline pipeline{nullptr};
    };
    std::vector<PsxSurface> psx_surfaces_;
    vk::Pipeline surfacePipeline(std::int32_t shader);
    // Ultimo frame que dibujo la sombra de un vertex(): mientras sigan en la
    // escena las cascadas no se saltan su turno (como el viento de la
    // vegetacion), porque esa sombra se mueve sin cambiar ningun transform.
    std::uint64_t surface_shadow_frame_ = 0;
    bool surfaceTransparent(std::int32_t shader) const {
        return shader >= 0 && static_cast<std::size_t>(shader) < surface_transparent_.size() &&
               surface_transparent_[static_cast<std::size_t>(shader)] != 0;
    }
    // La sombra de vertex() del material (nula: la estandar).
    vk::Pipeline surfaceShadowPipeline(const SkinnedModel::Material& material, bool local) const {
        const std::int32_t shader = material.surface_shader;
        if (shader < 0 || static_cast<std::size_t>(shader) >= surface_shadow_pipelines_.size()) return vk::Pipeline{};
        return *surface_shadow_pipelines_[static_cast<std::size_t>(shader)][local ? 1 : 0];
    }
    vk::raii::DescriptorPool skin_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> skin_sets_;
    // Set 2 del vidrio, por frame (SkinnedPass::glassSetLayout).
    vk::raii::DescriptorPool glass_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> glass_sets_;

    // Huecos de sombra local que el frame anterior dibujaron algun actor: hay
    // que redibujarlos una vez mas cuando el actor sale, o su silueta se
    // quedaria congelada en la cache.
    std::array<bool, scene::kMaxShadowedSpotLights> spot_had_actor_{};
    std::array<bool, scene::kMaxShadowedPointLights> point_had_actor_{};
    // Caras del cubo (bits 0..5) que tocaba algo animado el frame anterior:
    // solo esas se redibujan una vez mas (antes, las 6 de la luz entera).
    std::array<std::uint8_t, scene::kMaxShadowedPointLights> point_had_faces_{};
    // Firma del terreno (trozos y LOD) con que se dibujo cada hueco: si el
    // terreno que ve la camara cambia de detalle, el mapa se rehace.
    std::array<std::uint64_t, scene::kMaxShadowedSpotLights> spot_terrain_signature_{};
    std::array<std::uint64_t, scene::kMaxShadowedPointLights> point_terrain_signature_{};
    // Error que puede tener en el mundo, por metro de distancia a la camara,
    // la malla simplificada (LOD) que ve la camara. El shader lo suma al
    // desplazamiento de las sombras locales.
    float lod_error_per_meter_ = 0.0f;

    // Reparto del frustum entre cascadas; se recalcula cada frame.
    scene::ShadowCascades cascades_{};
    // Actualizacion escalonada de las cascadas (ver updateUniforms): la que
    // tiene cada capa del mapa, con que camara se dibujo, y cuales se
    // redibujan este frame.
    std::array<scene::ShadowCascade, scene::kShadowCascadeCount> rendered_cascades_{};
    std::array<core::Vec3, scene::kShadowCascadeCount> rendered_cascade_camera_{};
    // Hacia donde miraba la camara al dibujarla: los proyectores se filtran
    // con el trozo de vista de entonces (shadow_slice_frustums_), asi que si
    // gira mas que el margen del trozo la cascada se redibuja.
    std::array<core::Vec3, scene::kShadowCascadeCount> rendered_cascade_forward_{};
    // TerrainPass::sunShadowSignature() con que se dibujo cada cascada: si el
    // terreno que cae en ella cambia (tesela que entra o sale, se esculpe, otro
    // LOD), se rehace. Girar la camara no la cambia.
    std::array<std::uint64_t, scene::kShadowCascadeCount> terrain_shadow_signature_{};
    std::uint64_t cascadeTerrainSignature(std::uint32_t cascade) const {
        return terrain_pass_.sunShadowSignature(rendered_cascades_[cascade].light_view_projection, cascadeVolume(cascade),
                                                0.0f, sun_shadow_layers_);
    }
    // Lo que el sol puede tapar dentro de una cascada (la que tiene el mapa).
    scene::SunShadowVolume cascadeVolume(std::uint32_t cascade) const {
        return scene::shadowVolume(rendered_cascades_[cascade], shadow_light_travel_, shadow_map_.resolution(),
                                   cascades_.casterMargin());
    }

    // --- Sombras lejanas ---
    // Los niveles tal como estan dibujados en su cuarto de la ultima capa del
    // mapa (lo que no se mueve), con que sol y cuando, y cuales se redibujan
    // este frame. `stale`: algo cambio dentro desde entonces.
    std::array<scene::FarShadowLevel, scene::kFarShadowLevels> far_levels_{};
    std::array<core::Vec3, scene::kFarShadowLevels> far_level_light_{};
    std::array<std::uint64_t, scene::kFarShadowLevels> far_level_frame_{};
    std::array<std::uint64_t, scene::kFarShadowLevels> far_terrain_signature_{};
    std::array<bool, scene::kFarShadowLevels> far_level_valid_{};
    std::array<bool, scene::kFarShadowLevels> far_level_stale_{};
    std::array<bool, scene::kFarShadowTiles> far_due_{};
    std::uint32_t far_level_count_ = 0;  // 0 = sin sombras lejanas
    scene::FarShadowLevel far_animated_{};  // el cuarto de lo animado, cada frame
    bool far_animated_on_ = false;
    bool far_layer_ready_ = false;  // la capa ya salio de su layout inicial
    bool still_view_ = false;       // renderToTexture(..., still)
    bool far_borrowed_ = false;     // los niveles son los de una foto suelta, no los de la vista principal
    std::uint64_t far_frame_ = 0;
    std::uint64_t far_last_redraw_ = 0;
    // Un nivel que se rehace a trozos (v42): franjas del cuarto, una por frame, en
    // una imagen aparte; con la ultima se copia a su sitio y empieza a valer. De
    // golpe, una ciudad entera son 5 ms en un solo frame.
    struct FarShadowJob {
        int level = -1;  // -1: ninguno
        scene::FarShadowLevel fit{};
        core::Vec3 light{};
        std::vector<std::uint32_t> edges;  // donde empieza cada franja (texeles) y el final
        std::uint32_t strip = 0;           // la de este frame
        bool draw = false;                 // este frame hay franja
        std::uint64_t terrain_signature = 0;
        core::Mat4 strip_view_projection{};
        bool last() const { return strip + 2 >= edges.size(); }
    };
    FarShadowJob far_job_{};
    bool far_slices_ = true;
    void planFarStrips(std::uint32_t tile_size);
    void setFarStrip(std::uint32_t tile_size);
    void recordFarStrip(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Lo que no se mueve de un nivel (o lo animado) en `area` de `view`.
    void drawFarShadowArea(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const vk::raii::ImageView& view,
                           const vk::Rect2D& area, std::uint32_t tile, const scene::FarShadowLevel& level,
                           const core::Vec3& light, const core::Mat4& view_projection);
    std::uint64_t far_content_next_ = 0;
    float far_content_ = 0.0f;
    // El mapa que hay no es el que piden los ajustes (tamano, capa lejana).
    bool wantsFarShadowLayer() const { return !device_.compatMode() && mobile_level_ < 0 && user_graphics_.far_shadows; }
    bool shadowMapOutdated() const {
        return desiredShadowResolution() != shadow_map_.resolution() || wantsFarShadowLayer() != shadow_map_.hasFarLayer();
    }
    std::array<bool, scene::kShadowCascadeCount> cascade_due_{};
    // Algo pequeno para sus texeles cambio dentro de la cascada (se movio,
    // entro o salio) y no la forzo: en su siguiente turno se redibuja aunque
    // el encuadre no haya cambiado.
    std::array<bool, scene::kShadowCascadeCount> cascade_stale_{};
    // Con la cache de lo estatico (ShadowMap::hasStaticCache): la cascada
    // tiene actores animados este frame / los tenia el anterior (hay que
    // borrar su silueta). cascade_due_ es entonces "redibujar lo estatico".
    std::array<bool, scene::kShadowCascadeCount> cascade_animated_{};
    std::array<bool, scene::kShadowCascadeCount> cascade_had_animated_{};
    // La capa de la cache tiene lo estatico de rendered_cascades_ (si no, lo
    // estatico se dibujo directo al mapa y es el mapa quien lo tiene: ningun
    // animado se ha dibujado encima desde entonces). Y si la cache ya salio
    // de su layout inicial (si no, se usa como indefinida).
    std::array<bool, scene::kShadowCascadeCount> shadow_cache_valid_{};
    bool shadow_cache_layout_ready_ = false;
    bool cascades_valid_ = false;
    // Sin sombras del sol, el mapa ya esta limpio (nada ocluye).
    bool cascades_clear_ = false;
    // El terreno o los voxeles cambiaron: los mapas de las luces locales se
    // redibujan (su cache solo vigila a los actores).
    bool local_static_dirty_ = true;
    void staticGeometryChanged() {
        cascades_valid_ = false;
        far_level_stale_.fill(true);  // (las lejanas, por turnos)
        local_static_dirty_ = true;
        path_tracing_reset_ = true;
    }
    // --- Path tracing ---
    bool path_tracing_ = false;
    bool path_tracing_reset_ = true;
    bool path_tracing_layout_ready_ = false;
    std::uint32_t path_tracing_samples_ = 0;
    std::uint32_t path_tracing_max_samples_ = 4096;
    std::uint32_t path_tracing_bounces_ = 4;
    std::uint64_t path_tracing_lights_hash_ = 0;
    core::Mat4 path_tracing_view_projection_ = core::Mat4::identity();
    VulkanImage path_tracing_accumulation_{};  // RGBA32F: suma de caminos por pixel
    void recordPathTracePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    float path_tracing_sun_angle_ = 0.53f;  // grados
    // --- Path tracing en tiempo real (DLSS Ray Reconstruction) ---
    // rr_ready_: la feature existe para los destinos de ahora
    // (configureVendorUpscaler). rr_guides_this_frame_: este frame se trazo (y
    // sus guias valen): si no, escala el TAA.
    bool path_tracing_realtime_ = false;
    std::uint32_t path_tracing_realtime_bounces_ = 3;
    std::uint32_t path_tracing_realtime_samples_ = 1;
    bool rr_ready_ = false;
    bool rr_guides_this_frame_ = false;
    std::string rr_error_;
    ComputePass rr_guides_pass_{};
    vk::raii::DescriptorPool rr_guides_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> rr_guides_sets_;  // por frame
    VulkanImage rr_diffuse_albedo_{};
    VulkanImage rr_specular_albedo_{};
    VulkanImage rr_normal_roughness_{};
    RayTracing::Push pathTracePush(float samples, std::uint32_t bounces, bool trace) const;
    void recordPathTraceRealtimePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    std::uint64_t cascade_frame_ = 0;
    // Matrices, huecos y cache de las sombras de focos y luces puntuales.
    scene::LocalLightShadows local_shadows_{};

    vk::raii::DescriptorPool descriptor_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> lighting_sets_;
    std::vector<vk::raii::DescriptorSet> post_process_sets_;

    // Descriptores del SSAO (uno por frame: leen la camara de ese frame), del
    // bloom (uno por nivel) y de la composicion.
    vk::raii::DescriptorPool post_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> ssao_sets_;
    std::vector<vk::raii::DescriptorSet> bloom_down_sets_;
    std::vector<vk::raii::DescriptorSet> bloom_up_sets_;
    std::vector<vk::raii::DescriptorSet> composite_sets_;
    std::vector<vk::raii::DescriptorSet> light_shaft_sets_;
    // Motion blur y profundidad de campo (camera_fx.frag): copia de la imagen
    // HDR que leen y escriben encima.
    FullscreenPass camera_fx_pass_{};
    std::vector<vk::raii::DescriptorSet> camera_fx_sets_;
    VulkanImage camera_fx_source_{};
    // Lo mas cercano de cada zona (dof_tiles.frag): cada pixel recoge solo
    // hasta donde puede llegarle algo desenfocado.
    FullscreenPass dof_tiles_pass_{};
    std::vector<vk::raii::DescriptorSet> dof_tiles_sets_;
    VulkanImage dof_tiles_{};
    bool dof_tiles_ready_ = false;  // recien creada: sin layout
    core::Vec2 sun_screen_uv_{};
    float sun_screen_weight_ = 0.0f;  // 0..1: en pantalla y sobre el horizonte
    void recordCameraFxPass(const vk::raii::CommandBuffer& cmd);
    std::vector<vk::raii::DescriptorSet> taa_sets_;
    std::vector<vk::raii::DescriptorSet> easu_sets_;
    std::vector<vk::raii::DescriptorSet> rcas_sets_;
    std::vector<vk::raii::DescriptorSet> ssgi_sets_;  // uno por frame
    std::vector<vk::raii::DescriptorSet> ssr_sets_;   // uno por frame
    std::vector<vk::raii::DescriptorSet> ssr_resolve_sets_;  // uno por frame
    // Filtro de la GI: pool propio. Temporal: uno por frame. A trous: [frame]
    // [captura de la sonda o no][iteracion] (la captura no toca la historia).
    vk::raii::DescriptorPool gi_filter_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> gi_temporal_sets_;
    std::vector<vk::raii::DescriptorSet> gi_atrous_sets_;
    std::vector<vk::raii::DescriptorSet> gi_guide_sets_;
    std::vector<vk::raii::DescriptorSet> histogram_sets_;
    std::vector<vk::raii::DescriptorSet> exposure_average_sets_;

    // Exposicion manual (con la auto-exposicion apagada); sigue a la luz de
    // dia.
    float exposure_ = 1.0f;
    float displayed_exposure_ = 1.0f;
    // Corte de camara / cambio de vista (invalidateHistory desde fuera): la
    // proxima auto-exposicion salta al objetivo en vez de adaptarse.
    bool exposure_reset_pending_ = false;
    float last_daylight_ = 1.0f;  // luz del dia del ultimo frame (vision nocturna con exposicion manual)
    float displayed_luminance_ = 0.0f;

    // Datos de este frame para el cielo, el IBL y los rayos de luz.
    GpuSkyPush sky_push_{};
    core::Vec3 ibl_light_radiance_{};
    core::Vec3 ibl_to_light_{0.0f, 1.0f, 0.0f};
    GpuLightShaftPush light_shaft_push_{};
    // Los rayos de luz se dibujaron este frame (si no, la composicion no los
    // lee) y su imagen ya es textura (layout valido para el descriptor).
    bool light_shafts_drawn_ = false;
    bool light_shafts_ready_ = false;
    // Cascada que se esta dibujando (-1: luz local o mapa de lluvia, sin
    // filtrar) y lo necesario para saber en que cascadas puede caer la sombra
    // de un animado: la camara de las sombras (profundidad de vista) y lo
    // largas que son (altura del sol). Se fijan en updateUniforms.
    int shadow_cascade_drawing_ = -1;
    core::Vec3 shadow_view_position_{};
    core::Vec3 shadow_view_forward_{0.0f, 0.0f, -1.0f};
    float shadow_length_per_meter_ = 1.0f;
    // Trozo de la vista que cubre cada cascada (algo mas ancho que la camara,
    // para aguantar un giro hasta que la cascada se redibuje; si gira mas, se
    // fuerza: rendered_cascade_forward_) y hacia donde va la luz: un
    // proyector cuya sombra barrida (hasta el fondo de la caja de la cascada,
    // shadow_slice_reach_) no lo toca no hace falta.
    std::array<core::Frustum, scene::kShadowCascadeCount> shadow_slice_frustums_{};
    std::array<float, scene::kShadowCascadeCount> shadow_slice_reach_{};
    // Lo mas bajo de cada trozo: hasta ahi puede caer la sombra de algo alto,
    // este lo lejos que este (shadowSweep).
    std::array<float, scene::kShadowCascadeCount> shadow_slice_lowest_{};
    // Metros que recorre la luz desde lo alto de un objeto (`top`) hasta lo mas
    // bajo del trozo de vista de una cascada.
    float shadowSweep(std::uint32_t slice, float top) const {
        const float drop = std::max(top - shadow_slice_lowest_[slice], 0.0f);
        return std::min(drop / std::max(-shadow_light_travel_.y, 0.02f), 6000.0f);
    }
    // Lo que la camara puede desplazarse antes de que la cascada se redibuje
    // (10 % de su alcance): engorda la prueba para que el trozo de vista de
    // cuando se dibujo siga cubriendo el de ahora.
    std::array<float, scene::kShadowCascadeCount> shadow_slice_pad_{};
    bool shadow_slices_valid_ = false;
    core::Vec3 shadow_light_travel_{0.0f, -1.0f, 0.0f};
    bool bloom_ready_ = false;  // nivel 0 del bloom ya como textura (para cuando no se dibuja)

    // Tiempo entre frames para la adaptacion de la exposicion.
    std::chrono::steady_clock::time_point last_frame_time_{};
    float frame_delta_seconds_ = 0.0f;

    std::vector<VulkanBuffer> camera_buffers_;
    std::vector<VulkanBuffer> light_buffers_;
    // Luces por clusteres, por frame en vuelo (crecen al doble; la fence del
    // frame garantiza que la GPU ya no los lee): cabecera + GpuClusterLight y
    // las listas de cada cluster. En la CPU, lo de este frame (se reutiliza).
    std::vector<VulkanBuffer> cluster_light_buffers_;
    std::vector<VulkanBuffer> cluster_grid_buffers_;
    std::vector<GpuClusterLight> cluster_lights_;
    std::vector<std::uint32_t> cluster_items_;
    struct ClusterSpan {
        std::uint16_t c0, c1, r0, r1, s0, s1;  // columnas, filas y rebanadas (inclusive)
    };
    std::vector<ClusterSpan> cluster_spans_;
    std::uint32_t cluster_light_count_ = 0;  // estadistica: luces por clusteres este frame
    std::vector<VulkanBuffer> fog_volume_buffers_;  // GpuFogVolumes por frame (volumen del aire)
    std::vector<FogVolume> fog_volumes_;
    // --- Volumen del aire (AirVolume.h): niebla, polvo y volumenes de niebla ---
    AirVolume air_volume_{};
    void applyAirVolume();   // al empezar el frame: crearlo o cambiarle el tamano (GPU parada)
    float airReach() const;  // hasta donde llega (m)
    float airSlices() const;
    // La vista que dejo la historia (la principal del frame anterior).
    core::Mat4 air_previous_view_projection_ = core::Mat4::identity();  // sin jitter
    core::Vec3 air_previous_camera_{};
    float air_previous_reach_ = 250.0f;
    float air_previous_slices_ = 96.0f;
    bool air_history_valid_ = false;
    std::uint32_t air_frame_ = 0;               // sucesion de los puntos de muestreo
    std::uint32_t air_turn_ = 0;                // que rebanadas tocan (volumetric_froxels.comp)
    int air_turns_ = 0;                         // setAirTurns
    float air_seconds_ = 1.0f / 60.0f;          // lo que dura un frame, suavizado
    double fog_wind_offset_[3] = {0.0, 0.0, 0.0};  // lo que ha avanzado el viento de la niebla (m)
    // GpuLights::air_volume, fog_color y fog_range de este frame (pathTracePush).
    std::array<core::Vec4, 3> fog_lights_{};
    std::vector<VulkanBuffer> shadow_buffers_;
    std::vector<VulkanBuffer> local_shadow_buffers_;


    vk::raii::CommandPool command_pool_{nullptr};
    std::vector<vk::raii::CommandBuffer> command_buffers_;
    ParallelCommands parallel_commands_;  // v42: los secundarios que graban los hilos
    // El principal de este frame en vuelo (su fence ya se espero), vacio.
    const vk::raii::CommandBuffer& freshCommands();
    std::mutex surface_param_mutex_;  // pushSurfaceParams desde los tramos

    std::vector<vk::raii::Semaphore> image_available_;
    std::vector<vk::raii::Fence> in_flight_fences_;
    std::vector<vk::raii::Semaphore> render_finished_;

    std::uint32_t current_frame_ = 0;
    std::uint64_t frame_count_ = 0;
    std::uint64_t triangle_count_ = 0;
    bool triangles_dirty_ = false;  // entro un modelo: se vuelven a contar en el siguiente frame

    std::uint32_t window_width_ = 0;
    std::uint32_t window_height_ = 0;
    bool framebuffer_resized_ = false;
    bool initialized_ = false;
    std::function<void(float, const char*)> loading_callback_;
    std::function<void()> setup_callback_;
    bool shadows_enabled_ = true;
    bool editor_helpers_ = true;
    bool presenting_ = true;
    // Segunda vista del editor (drawFrame sin presentar): como las caras de la
    // sonda, no toca las historias temporales (GI, reflejos, TAA, exposicion,
    // vectores de movimiento) de la vista principal.
    bool secondary_view_ = false;
    bool isolated() const { return capturing_ || secondary_view_; }
    // Cambio de ajustes graficos: se aplica al empezar el frame siguiente
    // (applyPendingResize), no a mitad (la interfaz ya apunta a las imagenes).
    bool settings_dirty_ = false;
    GraphicsSettings graphics_{};       // en uso (con la escala del presupuesto)
    GraphicsSettings user_graphics_{};  // los del usuario
    void applyEffectiveGraphics();
    void installGraphics(const GraphicsSettings& settings);
    std::uint32_t desiredShadowResolution() const;
    std::uint32_t desiredTextureSize() const;
    HardwareProfile hardware_{};
    FrameBudget budget_{};
    float frame_delta_override_ = -1.0f;
    bool budget_suspended_ = false;
    PostProcessSettings user_post_{};
    float applied_budget_scale_ = 1.0f;
    // Path tracing en tiempo real: lo que el presupuesto ha bajado la interna,
    // en escalones que son modos de DLSS (rayReconstructionScale). Solo baja:
    // sube al cambiar los ajustes.
    float rr_budget_scale_ = 1.0f;
    bool shadow_map_dirty_ = false;
    // Con la VRAM pasada de su presupuesto unos segundos seguidos, el mapa de
    // sombras del sol baja a 4096 y va sin copia de lo estatico (a 6144, con la
    // capa lejana, son 720 MB). Antes lo pagaban las texturas (a un octavo de
    // su detalle) y DLSS, que el sistema sacaba a la memoria del PC (de 1 a
    // 11 ms). Se olvida al cambiar los ajustes graficos o de escena.
    bool shadow_memory_tight_ = false;
    int shadow_memory_over_ = 0;  // medidas seguidas (streamModels, cada medio segundo)
    void watchShadowMemory(std::uint64_t used, std::uint64_t limit, bool crowded);
    void forgetShadowMemory();
    std::uint32_t culled_small_ = 0;
    std::chrono::steady_clock::time_point last_budget_time_{};
    // Presupuesto con muestras frescas: cada hueco de frame recuerda si lo
    // grabo una vista extra (Render Texture, segunda vista del editor). Su
    // GPU se suma a la siguiente muestra de la vista principal.
    std::array<bool, kMaxFramesInFlight> slot_budget_extra_{};
    float budget_extra_ms_ = 0.0f;
    std::vector<GpuTiming> budget_extra_passes_;
    std::vector<GpuTiming> budget_passes_;  // la muestra que se pasa (sin reservar cada frame)
    // Suelo de la resolucion interna: escala del preset (con la de la VR) y
    // si no aplica (VR y movil tienen sus propios topes).
    float floor_base_scale_ = 1.0f;
    bool floor_exempt_ = false;
    // Sesgo de mips del escalado (desiredTextureFiltering): con la escala y
    // el escalador SIN el presupuesto adaptativo (preset, VR y tope de VRAM).
    // Asi un paso del presupuesto no cambia el sampler: antes cada paso
    // paraba la GPU y reescribia los sets de todos los modelos (un tiron, muy
    // visible en VR).
    float mip_bias_scale_ = 1.0f;
    Upscaler mip_bias_upscaler_ = Upscaler::Off;
    void updateRenderScaleFloor();
    // Nivel de salida de la palanca RenderScale segun el preset (si ya escala,
    // 0), el movil (0) y la VR (el del perfil).
    void updateRenderScaleStart();
    // Objetos diminutos: la histeresis (el que estaba oculto el frame
    // anterior) va por identidad en ActorMotion::tiny; solo en esta vista.
    bool tiny_hysteresis_view_ = false;
    vk::Extent2D render_extent_{0, 0};
    vk::Extent2D view_extent_request_{0, 0};  // 0 = el de la swapchain
    bool targets_dirty_ = false;              // otro tamano de vista: rehacer los destinos
    // Tamano de salida de la escena: el pedido o el de la ventana.
    vk::Extent2D outputExtent() const;
    void recreateRenderTargets();
    bool upscaling_ = false;  // hay pasada de escalado (TAA o FSR)
    bool taa_history_valid_ = false;
    std::uint32_t jitter_index_ = 0;
    core::Vec2 jitter_ndc_{};
    core::Mat4 motion_view_projection_ = core::Mat4::identity();  // sin jitter, frame anterior
    core::Mat4 taa_reproject_ = core::Mat4::identity();
    // Matrices del frame anterior (en el mundo) de cada actor, para los
    // vectores de movimiento: van tras las de este frame en el buffer.
    struct BoneRange {
        std::uint32_t model = 0;
        std::uint32_t start = 0;
        std::uint32_t count = 0;
        std::uint64_t id = 0;  // ActorDraw::id: el mismo actor el frame anterior, por identidad
    };
    std::vector<core::Mat4> last_world_bones_;
    std::vector<BoneRange> last_bone_ranges_;
    // id -> indice en last_bone_ranges_: solo se construye si el orden cambio
    // (lo normal es encontrarlo en el siguiente hueco, como
    // previous_motion_lookup_).
    std::unordered_map<std::uint64_t, std::uint32_t> last_bone_lookup_;
    // Los de este frame (se intercambian con los de arriba): sin reservar
    // y liberar cientos de KB en cada frame.
    std::vector<core::Mat4> world_bones_now_;
    std::vector<std::uint8_t> glass_models_;  // recordGlassPass: 1 = el modelo tiene vidrio
    // (v42: solo se miran otra vez los modelos que cambiaron.)
    std::vector<std::uint64_t> glass_model_versions_;
    void updateGlassModels();
    std::vector<BoneRange> bone_ranges_now_;
    // VR estereo: los del frame anterior tambien para el segundo ojo (el
    // movimiento de los objetos es el mismo en los dos).
    std::vector<core::Mat4> stereo_last_world_bones_;
    std::vector<BoneRange> stereo_last_bone_ranges_;
    std::uint32_t motion_offset_ = 0;
    // La imagen que lee el post-proceso: la escalada o la de la escena.
    const VulkanImage& postSource() const { return upscaling_ ? upscaled_color_ : scene_color_; }
    // FSR 1 en la vista principal sin efectos que necesiten la imagen HDR a la
    // resolucion de pantalla (bloom, rayos de luz, profundidad de campo,
    // desenfoque de movimiento, auto-exposicion): la cadena corta.
    bool earlyPostChain() const;
    void recordEarlyPostChain(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordEarlyComposite(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    void recordCompositeTo(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const VulkanImage& target,
                           const vk::raii::DescriptorSet& set);
    void computeRenderExtent();
    void recordUpscalePass(const vk::raii::CommandBuffer& cmd);
    void recordOutputDepth(const vk::raii::CommandBuffer& cmd);
    bool output_depth_ready_ = false;
    bool sun_shadows_ = true;
    float sun_shadow_strength_ = 1.0f;
    bool sunShadows() const { return shadowsOn() && sun_shadows_; }
    // UNLIT: sombras de verdad en este modo (en Unlit ni cascadas ni luces locales).
    bool shadowsOn() const { return shadows_enabled_ && !game_unlit_ && (!psx() || psx_.shadows); }
    bool game_unlit_ = false;  // UNLIT (setGameUnlit)
    // --- Pipeline PSX (VulkanRendererPsx.cpp) ---
    RenderPipeline pipeline_ = RenderPipeline::Realistic;
    RenderPipeline wanted_pipeline_ = RenderPipeline::Realistic;  // el pedido (setRenderPipeline)
    PsxSettings psx_{};
    bool psx() const { return pipeline_ == RenderPipeline::Psx; }
    // Esta vista lleva el aspecto PSX (los modos de depuracion, no).
    bool psxNow() const {
        const SceneDrawMode mode = drawModeNow();
        return psx() && (mode == SceneDrawMode::Lit || mode == SceneDrawMode::LitWireframe) && lightmapDebugView() == 0;
    }
    // Una iluminacion sencilla (Unlit o PSX): sobra lo que solo lee la realista.
    bool simpleLighting() const { return game_unlit_ || psx(); }
    GraphicsSettings psxGraphics() const;
    vk::Extent2D psxRenderExtent() const;
    void watchPsxResolution();
    void createPsxBuffers();
    void destroyPsx();
    // Las pipelines del PSX que se estan compilando en otros hilos.
    struct PsxWarmup {
        std::atomic<std::uint32_t> left{0};  // tareas sin terminar
        struct Surface {                     // un .crshader (PsxSurface) con su codigo
            std::size_t index = 0;
            std::vector<std::uint32_t> vertex;
            std::vector<std::uint32_t> fragment;
            bool transparent = false;
            vk::raii::Pipeline pipeline{nullptr};
        };
        std::vector<Surface> surfaces;
    };
    std::shared_ptr<PsxWarmup> psx_warmup_;
    bool psx_prepared_ = false;
    bool preparePsx(bool wait);
    void createPsxPresentPass();
    bool ensurePsxPresent();
    void writePsxPresentDescriptor();
    void writePsxFrameDescriptor(std::uint32_t frame_index);
    void selectPipeline();
    void updatePsx(const scene::Camera& camera, const scene::LightSet& lights, const GpuLights& light_data,
                   std::uint32_t frame_index);
    void psxTransparentFog(GpuTransparentFog& fog) const;
    // Metros que se ven (0 = todos), por su niebla o por la distancia de dibujo:
    // la camara recorta ahi.
    float psxReach() const;
    void recordPsxPost(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Tope de triangulos por modelo (PsxSettings::triangles). La malla recortada
    // (asset::limitTriangles) se hace en los hilos de streaming y se le pone a su
    // SkinnedModel como un nivel mas (setLimited); mientras llega, se ve la
    // entera. Se guardan al volver al realista (unos KB cada una): regresar al
    // PSX es inmediato.
    struct PsxMesh {
        core::SharedVector<std::uint32_t> of;   // de que geometria salio
        std::vector<std::uint8_t> kinds;        // y con que materiales (asset::MeshLimitSource)
        std::uint32_t limit = 0;                // 0: aun no hay
        std::shared_ptr<VulkanBuffer> indices;  // nulo: el modelo no pasa del tope
        std::vector<asset::SubMesh> submeshes;
    };
    struct PsxMeshJob;
    std::vector<PsxMesh> psx_meshes_;  // por modelo
    std::vector<std::shared_ptr<PsxMeshJob>> psx_mesh_jobs_;
    std::uint32_t psx_mesh_limit_ = 0;  // el tope de los trabajos, y desde cuando se pide
    std::chrono::steady_clock::time_point psx_mesh_asked_{};
    void updatePsxMeshes(const scene::Scene& scene);
    void clearPsxMeshes();
    bool psxLimited(const SkinnedModel& model) const {
        return model.hasLimited() && psx_.triangles > 0 && psxNow();
    }
    std::vector<VulkanBuffer> psx_buffers_;  // GpuPsx, por frame en vuelo
    std::vector<std::pair<float, GpuPsxLight>> psx_lights_;  // (cuanto alumbra, luz): las de este frame
    // La salida (psx_present.frag): la imagen virtual a la ventana. Sus sets: 0
    // = la compuesta, 1.. = las de abajo.
    FullscreenPass psx_present_pass_{};
    vk::raii::DescriptorPool psx_present_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> psx_present_sets_;
    bool psx_present_tried_ = false;
    bool psx_present_ready_ = false;
    // Su post-procesado (psx_post.frag, PsxPostSettings), que se crea al
    // usarlo. Dos imagenes para la vista principal, que se turnan (la estela y
    // el entrelazado leen la de antes), y otra para las demas vistas.
    static constexpr std::size_t kPsxOtherView = 2;
    void createPsxPostPass();
    bool ensurePsxPost(const vk::raii::CommandBuffer& cmd);
    void releasePsxPostImages();
    // La imagen que toca ensenar (indice de psx_present_sets_).
    std::size_t recordPsxGrade(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    FullscreenPass psx_post_pass_{};
    std::array<VulkanImage, 3> psx_post_images_{};
    vk::raii::DescriptorPool psx_post_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> psx_post_sets_;  // el que escribe cada imagen
    bool psx_post_tried_ = false;
    bool psx_post_ready_ = false;
    int psx_post_last_ = -1;           // la ultima de la vista principal (-1 = ninguna: sin historia)
    std::uint64_t psx_post_frame_ = 0;  // y cuando se hizo
    float psx_post_age_ = 0.0f;        // segundos desde entonces
    float psx_wave_phase_ = 0.0f;      // vueltas de las ondas
    std::uint32_t psx_field_ = 0;      // que mitad de las lineas toca (entrelazado)
    // Ultimo frame con una vista en PSX, y si las imagenes estan a la resolucion
    // de la ventana porque hace rato que no hay ninguna (watchPsxResolution).
    std::uint64_t psx_drawn_frame_ = 0;
    bool psx_full_resolution_ = false;
    // UNLIT: este dibujo usa la iluminacion minima (no en los modos de depuracion de la vista Escena).
    bool unlitLightingNow() const { return game_unlit_ && drawModeNow() == SceneDrawMode::Lit && lightmapDebugView() == 0; }
    // Las cascadas del sol tienen quien las lea. Con el sol horneado entero
    // la iluminacion de lo opaco no las mira (su luz y su sombra van en la GI
    // horneada), pero el agua, el vidrio, la luz volumetrica y los fluidos si:
    // sin ellos en la escena no se dibujan (ni las sombras del sol por rayos).
    bool sunCascadesNeeded(const core::Vec3& sun_direction) const;
    bool sceneHasGlass() const;
    // Lo que decidio la programacion de cascadas de este frame (lo usa
    // recordShadowPass; en VR, el del primer ojo).
    bool sun_cascades_needed_ = true;
    // Ajustes por gama del escritorio (F2-8: alcance de sombras y sesgo de
    // LOD). El movil y la VR tienen su propio perfil: sin ellos.
    bool tierBiasActive() const { return mobile_level_ < 0 && !xr_.running(); }
    bool cascade_debug_ = false;
    bool clouds_enabled_ = true;
    bool clouds_allowed_ = true;  // tope del renderizador (setCloudsAllowed)
    // Hay nubes que dibujar: la escena las pide, el tope las deja, sin cielo
    // fotografiado y con algo de cobertura (a 0 el rayo recorria la capa para
    // nada).
    bool cloudsActive() const {
        return clouds_enabled_ && clouds_allowed_ && !simpleLighting() && !environmentActive() &&  // UNLIT, PSX
               cloud_settings_.coverage > 0.0f;
    }
    int mobile_level_ = -1;
    int lite_lighting_forced_ = -1;  // -1 = lo decide el presupuesto
    int sky_frames_skipped_ = 0;
    bool sky_recorded_once_ = false;
    // Lo que define el cielo y el IBL la ultima vez que se rehicieron (sol,
    // luna, luz del entorno, foto HDR, suelo mojado): igual = no se rehacen.
    std::array<float, 16> sky_signature_{};
    // Lo del color del cielo (GpuSkyPush desde `custom`), en palabras de 32 bits.
    static constexpr std::size_t kSkyCustomWords = 24;
    std::array<std::uint32_t, kSkyCustomWords> sky_custom_signature_{};
    std::uint32_t environment_generation_ = 0;
    bool environment_enabled_ = true;
    bool rt_enabled_ = true;
    bool occlusion_culling_enabled_ = true;
    // Los mapas locales se conservan entre frames (cache), asi que solo el
    // primero parte de un layout indefinido.
    bool local_shadow_layout_ready_ = false;
    // Mapas de sombra locales a demanda (LocalShadowMaps): que arrays hacen
    // falta y desde que frame no se usa cada uno (se sueltan tras un rato).
    bool local_shadow_maps_dirty_ = false;
    bool want_spot_shadow_maps_ = false;
    bool want_point_shadow_maps_ = false;
    std::uint64_t spot_shadow_maps_used_frame_ = 0;
    std::uint64_t point_shadow_maps_used_frame_ = 0;
    void requestLocalShadowMaps();
    void applyLocalShadowMaps();
    // La cache estatica de las cascadas (ShadowMap::createStaticCache), solo
    // con personajes animados que proyectan sombra.
    bool shadow_cache_dirty_ = false;
    bool want_shadow_cache_ = false;
    std::uint64_t shadow_cache_used_frame_ = 0;
    void applyShadowCache();
    // Filtrado de las texturas de los materiales (anisotropico y sesgo de los
    // mips): al empezar el frame (drawFrame), con la GPU parada, se rehacen
    // los samplers de las pasadas y los sets que los usan. El primer frame
    // pone el del perfil (las pasadas se crean con 8x).
    bool texture_filtering_dirty_ = true;
    TextureFiltering applied_texture_filtering_{};
    TextureFiltering desiredTextureFiltering() const;
    void applyTextureFiltering();

    // --- Salida de imagen (VulkanRendererOutput.cpp) ---
    // Baja latencia.
    int low_latency_override_ = -1;
    int hdr_output_override_ = -1;
    LowLatencyMode latency_mode_ = LowLatencyMode::Off;
    LatencyBackend latency_backend_ = LatencyBackend::None;
    std::uint64_t present_id_ = 0;  // el ultimo enviado (0 = ninguno)
    bool latency_frame_begun_ = false;
    int reflex_applied_mode_ = -1;  // setLatencySleepModeNV aplicado a esta swapchain
    vk::raii::Semaphore latency_semaphore_{nullptr};  // Reflex (linea de tiempo)
    std::uint64_t latency_sleep_value_ = 0;
    LatencyMeter latency_meter_;
    std::array<std::uint64_t, kMaxFramesInFlight> slot_present_id_{};
    std::uint64_t latency_reported_id_ = 0;  // Reflex: ultimo frame medido
    std::uint64_t latency_waited_id_ = 0;    // present_wait: ultimo frame esperado
    std::uint32_t reflex_applied_interval_us_ = 0;  // tope de FPS dado a Reflex
    bool reflex_out_of_band_ = false;  // cola de transferencia avisada (vkQueueNotifyOutOfBandNV)
    LatencyBreakdown latency_breakdown_{};  // Reflex: latencia del PC por partes
    // pNext de los envios (deben vivir hasta la llamada).
    vk::PresentIdKHR present_id_info_{};
    std::uint64_t present_id_value_ = 0;
#if defined(VK_NV_low_latency2)
    vk::LatencySubmissionPresentIdNV latency_submit_info_{};
#endif
    // Lo que la swapchain debe pedir (HDR, modo de latencia de Reflex) con los
    // ajustes y las CVars de ahora. true si cambia (hay que rehacerla).
    bool prepareSwapchainOutput();
    void applyLatencyMode();          // tras crear la swapchain o cambiar el modo
    // Espera de baja latencia (una vez por frame). `from_loop`: desde
    // beginLatencyFrame (antes de leer la entrada); si no, desde drawFrame.
    void latencySleep(bool from_loop = false);
    void latencyFenceDone(std::uint32_t slot);  // la fence del hueco acabo (medida estimada)
    void latencyBeforeSubmit(vk::SubmitInfo& submit);
    void latencyAfterSubmit();
    void latencyBeforePresent(vk::PresentInfoKHR& present);
    void latencyAfterPresent();
    void latencyMarker(int marker) const;  // VkLatencyMarkerNV (Reflex)
    // Salida HDR: la escena (FXAA) y la UI van a dos imagenes SDR y
    // hdr_output.frag las compone en la swapchain (PQ o scRGB) con el brillo
    // de papel; las luces de la escena salen del mapa de ganancia (la imagen
    // HDR antes del tono). Sin HDR, nada de esto existe.
    VulkanImage hdr_ui_scene_{};
    VulkanImage hdr_ui_layer_{};
    FullscreenPass hdr_output_pass_{};
    vk::Format hdr_output_format_ = vk::Format::eUndefined;
    vk::raii::DescriptorPool hdr_output_pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> hdr_output_sets_;
    bool hdrOutputReady() const;
    // (RM2) Mapa de ganancia por canal: composite.frag con CRAMION_HDR_GAIN
    // (el tonemapper elegido, en HDR entre SDR) a una imagen RGBA16F del
    // tamano de ldr_color_; y una copia de ldr_color_ tras la composicion
    // (antes de la UI en el mundo, los planos de video, los contornos y los
    // gizmos): donde la imagen final ya no es la de la composicion no se
    // aplica la ganancia (la UI en el mundo no deslumbra).
    FullscreenPass hdr_gain_pass_{};
    VulkanImage hdr_gain_{};
    VulkanImage hdr_scene_snapshot_{};
    bool hdr_gain_frame_ = false;      // este frame escribio el mapa
    bool hdr_snapshot_frame_ = false;  // este frame copio la escena
    // Los sets de hdr_output_sets_ tienen todos sus bindings escritos (si no,
    // la salida HDR no se graba: nada de descriptores sin escribir).
    bool hdr_output_written_ = false;
    bool hdrGainWanted() const;        // vista principal con salida HDR
    void ensureHdrSceneTargets();      // con el tamano de ldr_color_ (bajo waitIdle)
    void recordHdrGain(const vk::raii::CommandBuffer& cmd, const vk::raii::DescriptorSet& composite_set);
    void recordHdrSceneSnapshot(const vk::raii::CommandBuffer& cmd);
    GpuPostProcessPush postProcessPush() const;  // FXAA y nitidez (VulkanRenderer.cpp)
    void createOutputTargets();   // tras crear la swapchain
    void destroyOutputResources();
    void writeOutputDescriptors();  // desde updatePostDescriptors
    void recordHdrPostProcess(const vk::raii::CommandBuffer& cmd, std::uint32_t image_index);
    // LUT 3D (.cube) de la gradacion (PostProcessSettings::color_lut): una
    // textura 3D enlazada siempre en composite.frag (binding 7; identidad de
    // 2x2x2 sin LUT). (RM2) Cache de unas pocas LUT ya subidas: cambiar de
    // una a otra (volumenes) no vuelve a leer el disco ni espera a la GPU; el
    // binding 7 de cada hueco de frame se reescribe cuando ese hueco ya no
    // esta en vuelo. Editar el .cube en disco lo recarga (se mira cada
    // segundo la fecha del archivo de la LUT en uso).
    struct ColorLutTexture {
        std::string path;  // "" = la identidad
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
        std::uint32_t size = 0;
        core::Vec3 domain_min{0.0f, 0.0f, 0.0f};
        core::Vec3 domain_max{1.0f, 1.0f, 1.0f};
        std::filesystem::file_time_type file_time{};
        std::uint64_t last_use = 0;
        bool stale = false;  // el archivo cambio: se suelta en cuanto ningun hueco la use
    };
    std::vector<std::unique_ptr<ColorLutTexture>> color_luts_;
    ColorLutTexture* color_lut_active_ = nullptr;  // la de la ruta pedida (nulo: ninguna valida)
    std::array<vk::ImageView, kMaxFramesInFlight> color_lut_bound_{};  // la del binding 7 de cada hueco
    std::string color_lut_failed_;  // la ultima que no se pudo leer (no reintentar cada frame)
    std::filesystem::file_time_type color_lut_failed_time_{};  // ... salvo si el archivo cambia
    std::chrono::steady_clock::time_point color_lut_checked_{};
    std::uint64_t color_lut_uses_ = 0;
    ColorLutTexture* uploadColorLut(const CubeLut& lut, const std::string& path);
    ColorLutTexture* loadColorLut(const std::string& path);  // leer el .cube y subirlo (nulo si falla)
    ColorLutTexture* colorLutIdentity();
    void updateColorLut();          // al empezar el frame: otra ruta (o el archivo cambio) -> cargar
    void writeColorLutDescriptors();  // todos los huecos (bajo waitIdle)
    void bindColorLutSlot(std::uint32_t frame_index);  // el hueco de este frame (ya no esta en vuelo)
    void releaseColorLuts();        // soltar las que sobran y no usa ningun hueco
    void fillColorLutSettings(GpuCompositeSettings& settings, std::uint32_t frame_index);

public:
    // --- Transparentes (Cramion 3.0, v3-transparentes; VulkanRendererTransparents.cpp) ---
    // Niebla en lo transparente (CVar render.FogOnTransparents, TransparentFog.h):
    // 0 como antes, 1 la niebla analitica de lo opaco en todo lo transparente,
    // 2 ademas el volumen del aire (el modo compatible se queda en 1). Con el
    // volumen del aire en marcha lo leen todos, diga lo que diga: lo opaco de
    // detras ya lo lleva.
    void setTransparentFogMode(int mode) { transparent_fog_mode_ = std::clamp(mode, 0, 2); }
    int transparentFogMode() const { return transparent_fog_mode_; }
    // Orden entre familias (render.TransparentSort): vidrio, sprites,
    // particulas y VFX ordenados juntos por distancia (TransparentOrder.h).
    void setTransparentSort(bool enabled) { transparent_sort_ = enabled; }
    bool transparentSort() const { return transparent_sort_; }
    // Weighted blended OIT para particulas y VFX de mezcla alfa (render.Oit,
    // OitPass.h; nunca en el modo compatible).
    void setOitEnabled(bool enabled) { oit_requested_ = enabled; }
    bool oitEnabled() const { return oit_requested_; }

private:
    TransparentFog transparent_fog_;
    int transparent_fog_mode_ = 0;
    bool transparent_sort_ = false;
    bool oit_requested_ = false;
    void createTransparentFog();     // al iniciar, tras la sonda del cielo (su irradiancia)
    void destroyTransparents();
    void applyTransparents();  // al empezar el frame: OIT (GPU parada si hay que crear)
    void updateTransparentFog(std::uint32_t frame_index, const GpuCamera& camera, const GpuLights& lights);
    void bindTransparentFog(const vk::raii::CommandBuffer& cmd, vk::PipelineLayout layout, std::uint32_t set,
                            std::uint32_t frame_index) const;
    // Vidrio en dos tiempos (recordGlassPass = prepara + todo el tramo): el
    // orden comun lo dibuja por tramos entre lo demas.
    struct GlassDraw {
        const ActorDraw* actor;
        std::uint32_t submesh;
        bool fade = false;  // submalla opaca de un fundido suave: mezcla alfa
    };
    std::vector<GlassDraw> glass_draws_;  // de atras adelante (prepareGlassDraws)
    bool glass_indirect_ = false;         // con la oclusion de la GPU (glass_cull.comp)
    bool prepareGlassDraws(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // `surface`: solo las lunas que llevan rayos, para guardar la de delante
    // (glass_surface.frag; el renderizado abierto es el de sus destinos).
    void drawGlassRange(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, std::uint32_t first,
                        std::uint32_t count, bool surface = false);
    // --- Reflejos del vidrio por rayos (VulkanRendererGlass.cpp) ---
    // La luna que se ve delante en cada pixel traza su reflejo contra la escena
    // real; las de detras y todo lo demas, como sin rayos. Los destinos solo
    // ocupan (20 bytes por pixel) cuando hay vidrio y rayos: si no, 1 x 1.
    VulkanImage glass_surface_{};
    VulkanImage glass_depth_{};
    VulkanImage glass_reflection_{};
    bool glass_rays_wanted_ = false;       // hay vidrio que los lleva (prepareGlassDraws)
    bool glass_reflection_zero_ = true;    // la imagen esta a ceros: nadie la usa
    bool glassRaysNow() const;             // esta vista los traza
    bool rayTracedGlass(const SkinnedModel::Material& material) const;
    bool rayTracedGlass(const GlassDraw& glass) const;
    vk::Extent2D glassTargetsExtent() const;
    void createGlassTargets();             // (con la GPU parada)
    void writeGlassTargets();              // en los sets del vidrio y de los rayos
    void applyGlassTargets();              // al empezar el frame: crear o soltar
    void recordGlassReflections(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Los del barniz de lo opaco (clearcoat: la laca de un coche), en
    // glass_reflection_ antes de iluminar: el vidrio la reescribe despues.
    bool coat_rays_wanted_ = false;   // hay un material con barniz
    bool coat_rays_planned_ = false;  // las luces de este frame dicen que valen
    bool coatRaysNow() const;
    bool recordCoatReflections(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    float glassDrawDistance(const GlassDraw& glass, const TransparentSortKey& key) const;
    // VFX en dos tiempos (VulkanRendererVfx.cpp): vista, prepare y simulacion.
    bool prepareVfxDraws(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index);
    // Vidrio, sprites, particulas y VFX en un solo renderizado, ordenados
    // juntos (TransparentOrder.h). Sustituye a sus cuatro pasadas.
    void recordSortedTransparents(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, bool glass_on,
                                  bool sprites_on, bool particles_on, bool vfx_on);
    // OIT (render.Oit): particulas y VFX en lugar de sus dos pasadas (VFX
    // opacos, OIT de lo de mezcla alfa, composicion y despues lo aditivo).
    OitPass oit_pass_;
    bool oit_failed_ = false;              // no se pudo crear: no se reintenta
    vk::Extent2D oit_wanted_extent_{0, 0};  // destinos que pidio la ultima vista
    bool oitUsable(vk::Extent2D extent);
    void recordOitTransparents(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, bool particles_on,
                               bool vfx_on);
    // Los sprites y las particulas que ve la culling mask de esta vista
    // (capas de render, RM2-capas): la lista entera o, si hay algo que
    // quitar, `scratch` con lo que queda. Para recordSpritePass y
    // recordParticlePass y tambien para las dos de arriba (el orden comun y
    // el OIT de v3-transparentes), que si no dibujaban todas las capas.
    const SpriteDrawList& visibleSprites(SpriteDrawList& scratch) const;
    const ParticleDrawList& visibleParticles(ParticleDrawList& scratch) const;
    // Lightmaps subidos sin esperar (LightmapAtlas::upload con un UploadBatch;
    // VulkanRendererLightmaps.cpp): el atlas nuevo entra al empezar un frame
    // cuando su fence se cumple (el de antes, a la cola de retirada) y el set
    // de cada hueco se reescribe cuando ese hueco ya no esta en vuelo (bit
    // por hueco, como decal_sets_dirty_). CRAMION_LIGHTMAP_SYNC=1: como antes
    // (se espera a la GPU en setBakedLighting).
    std::shared_ptr<LightmapAtlas> pending_lightmap_atlas_;
    std::shared_ptr<UploadFence> pending_lightmap_fence_;
    std::uint32_t lightmap_sets_dirty_ = 0;
    void adoptLightmapAtlas();                          // al empezar el frame
    void refreshLightmapSet(std::uint32_t frame_index);  // tras esperar la fence del hueco

    // Pantalla de arranque (setSplashImage, VulkanRendererSplash.cpp). Al
    // final de la clase: se destruye antes que el dispositivo.
    struct SplashScreen;
    static void destroySplashScreen(SplashScreen* splash);
    void presentSplash(float fraction);
    void finishSplash();  // al final de initialize(): fuera y swapchain sin el uso de copias
    std::unique_ptr<SplashScreen, void (*)(SplashScreen*)> splash_{nullptr, &VulkanRenderer::destroySplashScreen};
    std::size_t max_append_jobs_ = 3;  // modelos subiendose a la vez (setLoadingBoost)
    bool loading_boost_ = false;
    // Los destinos se crearon con DLSS pedido y aun arrancando (DlssUpscaler::start):
    // mientras, TAA; cuando acaba, se crea (o se pasa a otros destinos, si no esta).
    bool dlss_awaited_ = false;
    void finishDlssStart();
    // v31-hilos: de que hueco del frame anterior salen los huesos previos de
    // cada dibujo (UINT32_MAX: los de ahora), para copiarlos en paralelo.
    std::vector<std::uint32_t> bone_sources_scratch_;
    // v31-hilos: la lista de actores de updateActors por tramos en paralelo
    // (VulkanRenderer.cpp): lo del primer paso (en serie) y las listas de
    // cada tramo, que se reutilizan de un frame a otro.
    struct ActorListScratch;
    static void destroyActorListScratch(ActorListScratch* scratch);
    std::unique_ptr<ActorListScratch, void (*)(ActorListScratch*)> actor_list_{nullptr,
                                                                              &VulkanRenderer::destroyActorListScratch};
    ActorListScratch& actorListScratch();

    // --- v42: la lista de dibujo que se conserva entre frames ---
    // (VulkanRendererActors.cpp) Cada objeto de la vista principal conserva su
    // dibujo, sus huesos, sus cajas y sus clusteres; en cada frame solo se
    // rehacen los que cambian (scene::Actor::revision, su modelo o su nivel de
    // detalle) y a la GPU solo se copia eso. Las demas vistas, la VR y el modo
    // compatible siguen por el camino de siempre.
public:
    void setPersistentActors(bool on) { persistent_actors_on_ = on; }
    // Las sombras del sol de lo rigido que se mueve, con las de lo animado
    // (ActorMotion::mobile); y los niveles lejanos, rehechos a trozos.
    void setMovingShadows(bool on) { moving_shadows_ = on; }
    void setFarShadowSlices(bool on) { far_slices_ = on; }
    // El agua, solo en los cuadros en que se ve alguna (WaterSight.h).
    void setWaterSight(bool on) { water_sight_on_ = on; }
    void setRainOnLens(bool on) { rain_on_lens_ = on; }
    // Cuantos pixeles puede desviarse un LOD (CVar render.LodPixelError): menos de
    // 0, lo que diga la escena; 0, sin LODs (la malla entera siempre).
    void setLodPixelError(float pixels) { lod_pixel_error_ = pixels; }
    // Entre cuantos frames se reparten las rebanadas del aire (0 = segun los FPS).
    void setAirTurns(int turns) { air_turns_ = turns; }
    // Medir tambien los tramos de dentro de la geometria, cada uno como un pase mas.
    void setGpuDetail(bool on) { gpu_detail_ = on; }
    // Grabar la geometria y las sombras del sol entre varios hilos (ParallelCommands.h).
    void setParallelRecording(bool on) { parallel_commands_.setEnabled(on); }
    struct PersistentActorStats {
        std::uint32_t draws = 0;      // objetos en la lista (0: no se usa)
        std::uint32_t rebuilt = 0;    // rehechos en el ultimo frame
        std::uint32_t moved_in_place = 0;  // de ellos, los que siguen en los mismos lotes
        std::uint32_t entered = 0;
        std::uint32_t left = 0;
        std::uint64_t uploaded_bytes = 0;  // a la GPU, en el ultimo frame
        std::uint32_t submeshes = 0;  // las de todos sus modelos
    };
    PersistentActorStats persistentActorStats() const;
private:
    struct ActorListView;
    struct PersistentActors;
    static void destroyPersistentActors(PersistentActors* actors);
    std::unique_ptr<PersistentActors, void (*)(PersistentActors*)> persistent_actors_{
        nullptr, &VulkanRenderer::destroyPersistentActors};
    bool persistent_actors_on_ = true;
    // Las listas que hay ahora en los miembros (actor_draws_, bone_staging_,
    // gpu_clusters_...) son las conservadas.
    bool actor_lists_persistent_ = false;
    bool tlas_marks_ = false;  // algun ActorDraw::in_tlas puesto
    // Al empezar updateActors: pone en los miembros las listas de la vista que
    // toca. true: la principal, por la lista conservada.
    bool enterActorLists(const scene::Scene& scene, bool main_view);
    void resetPersistentActors();
    void dropPersistentActors();  // otros modelos u otras coordenadas: de cero en el frame que viene
    void compactPersistentActors();
    // Los dibujos con geometria virtualizada (false: las listas no son las conservadas).
    bool persistentVirtualDraws(std::vector<std::uint32_t>& draws) const;
    std::vector<std::uint32_t> virtual_draws_scratch_;
    std::uint64_t other_bones_frame_ = 0;  // ultimo frame del camino de siempre (last_world_bones_)
    void updatePersistentActors(const scene::Scene& scene, const ActorListView& view, std::size_t& set_changes);
    void uploadPersistentClusters(std::uint32_t frame_index);
    void uploadPersistentBones(std::uint32_t frame_index);
    void checkPersistentActors(const scene::Scene& scene, std::uint32_t frame_index, const ActorListView& view);
    void checkPersistentUploads(std::uint32_t frame_index);
    // Otra vista (o una captura) escribio en los buffers de ese frame.
    void forgetPersistentUploads(std::uint32_t frame_index);
    void fillDrawRecords(const ActorDraw& draw, const scene::Actor& actor, bool lightmaps);
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_VULKAN_RENDERER_H
