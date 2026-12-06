#ifndef CRAMION_VK_DISPLAY_OUTPUT_H
#define CRAMION_VK_DISPLAY_OUTPUT_H

// Salida de imagen: que formato y espacio de color lleva la swapchain (SDR,
// HDR10 o scRGB), con que se baja la latencia (present_wait, NVIDIA Reflex o
// AMD Anti-Lag 2) y la medida de esa latencia. Todo lo de aqui es logica sin
// GPU (se prueba en CramionOutputTests); VulkanSwapchain y VulkanRenderer la
// usan con lo que dice el driver.
//
//   HDR10:  A2B10G10R10 / A2R10G10B10 con VK_COLOR_SPACE_HDR10_ST2084_EXT
//           (curva PQ, primarios BT.2020). Lo que ve el usuario va en nits.
//   scRGB:  R16G16B16A16_SFLOAT con VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT
//           (lineal, primarios sRGB, 1.0 = 80 nits, puede pasar de 1).
//   SDR:    lo de siempre (UNORM de 8 bits en sRGB no lineal).
// Sin la extension VK_EXT_swapchain_colorspace, o si la pantalla no ofrece
// ninguno de los dos, se vuelve a SDR sin avisar mas que en el log.
// (Sin Vulkan: lo incluye GraphicsSettings.h. La eleccion del formato de
// la swapchain esta en DisplayOutputVk.h.)

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cramion::gfx {

// Lo que pide el usuario (GraphicsSettings::hdr_output). El indice se guarda
// en Graphics.ini: no reordenar.
enum class HdrOutput : std::int32_t {
    Off = 0,    // SDR (por defecto)
    Auto = 1,   // HDR10 si la pantalla lo ofrece; si no, scRGB; si no, SDR
    Hdr10 = 2,  // solo HDR10 (PQ); si no, SDR
    ScRgb = 3,  // solo scRGB; si no, SDR
};

// Como se codifica lo que se escribe en la swapchain.
enum class OutputEncoding : std::int32_t {
    Sdr = 0,
    Hdr10Pq = 1,
    ScRgbLinear = 2,
};

const char* outputEncodingName(OutputEncoding encoding);

// --- Curvas de la salida HDR (las mismas que hdr_output.frag) ---
// PQ (SMPTE ST 2084): nits absolutos (0..10000) -> 0..1.
float pqEncode(float nits);
// 0..1 -> nits.
float pqDecode(float value);
// Brillo de papel y nits maximos validos (paper 80..500, max >= paper, <= 10000).
float clampPaperWhite(float nits);
float clampMaxNits(float nits, float paper_white);
// Pico de la pantalla en unidades del papel (max_nits / paper_white, >= 1).
float hdrPeakRatio(float max_nits, float paper_white);

// --- Mapa de ganancia (composite.frag con CRAMION_HDR_GAIN; los mismos
// calculos, para las pruebas) ---
// Cuanto del hombro HDR se usa segun el canal mas alto del SDR (0 en medios
// tonos: la imagen no cambia; 1 donde el SDR ya llega a su blanco).
float hdrShoulderWeight(float sdr_max);
// El mapa de ganancia de un pixel, como composite.frag con CRAMION_HDR_GAIN:
// `sdr` = T(x) y `extended` = peak * T(x / peak) (lineal, por canal); el
// hombro por el canal mas alto del SDR; la saturacion (`saturation`, 1 =
// neutra) y la viveza (`vibrance`, 0 = neutra) de la escena con los mismos
// pesos en el SDR y en el HDR (un look en blanco y negro sigue en blanco y
// negro); con el filtro de daltonismo (`colorblind` = su fuerza, 0..1) una
// ganancia comun (la de la luminancia). Por canal, 0..peak; 1 en medios tonos.
std::array<float, 3> hdrGain(const std::array<float, 3>& sdr, const std::array<float, 3>& extended, float peak,
                             float saturation = 1.0f, float vibrance = 0.0f, float colorblind = 0.0f);
// Cuanto tapa lo dibujado tras la composicion (UI en el mundo, video,
// gizmos) segun la mayor diferencia por canal (0..1, en unidades de 8 bits /
// 255) entre la imagen final y la copia de la composicion: 0 = no tapa.
float hdrUiCover(float max_abs_diff);

// --- Cache de LUT .cube del renderizador ---
struct LutCacheEntryState {
    bool pinned = false;  // la identidad, la de ahora o enlazada en algun hueco de frame
    bool stale = false;   // el archivo cambio en disco
    std::uint64_t last_use = 0;
};
// Que entrada soltar: primero una vieja (el archivo cambio) que nadie use;
// si hay mas de `max_entries`, la menos usada que no este fijada. -1 = ninguna.
int lutCacheVictim(const std::vector<LutCacheEntryState>& entries, std::size_t max_entries);

// --- Baja latencia ---
// Lo que pide el usuario (GraphicsSettings::low_latency). Indices en Graphics.ini.
enum class LowLatencyMode : std::int32_t {
    Off = 0,    // como siempre
    On = 1,     // la CPU no se adelanta a la GPU mas de un frame
    Boost = 2,  // ademas la GPU va a reloj alto (Reflex) / el ritmo mas corto
};

// Con que se consigue.
enum class LatencyBackend : std::int32_t {
    None = 0,
    PresentWait = 1,  // VK_KHR_present_id + VK_KHR_present_wait (cualquier fabricante)
    Reflex = 2,       // VK_NV_low_latency2 (NVIDIA Reflex)
    AntiLag = 3,      // VK_AMD_anti_lag (AMD Anti-Lag 2)
};

const char* latencyBackendName(LatencyBackend backend);
const char* lowLatencyModeName(LowLatencyMode mode);

// Extensiones de salida que se activaron en el dispositivo.
struct OutputExtensions {
    bool present_id = false;
    bool present_wait = false;
    bool nv_low_latency2 = false;
    bool amd_anti_lag = false;
    bool hdr_metadata = false;
};

// Reflex si la GPU lo tiene (necesita present_id para sus marcas), si no
// Anti-Lag 2, si no present_wait; sin nada, None (igual que antes).
LatencyBackend chooseLatencyBackend(LowLatencyMode mode, const OutputExtensions& ext);

// Con present_wait: hasta que present_id se espera antes de empezar el frame
// `next_id` (0 = no esperar). Activado deja uno en cola (la GPU no se queda
// sin trabajo); Boost espera al anterior (sin cola: menos latencia, menos FPS
// si la CPU y la GPU van justas).
std::uint64_t presentWaitTarget(LowLatencyMode mode, std::uint64_t next_id);

// Tope de FPS del juego para el driver: Reflex (minimumIntervalUs, 0 = sin
// tope) y Anti-Lag 2 (maxFPS, 0 = sin tope). Asi el ritmo lo marca la espera
// de baja latencia (antes de la entrada) y no un sleep despues del frame.
std::uint32_t reflexMinimumIntervalUs(float fps_cap);
std::uint32_t antiLagMaxFps(float fps_cap);
// Si el tope de FPS lo aplica el driver con este metodo (Reflex o Anti-Lag 2
// con un tope valido): entonces el bucle del juego no espera otra vez al
// final del frame (VulkanRenderer::frameRateCapByDriver).
bool latencyBackendCapsFps(LatencyBackend backend, float fps_cap);

// Tiempos de un frame que da Reflex (VkLatencyTimingsFrameReportNV, us).
struct ReflexFrameTimes {
    std::uint64_t present_id = 0;
    std::uint64_t input_sample = 0;
    std::uint64_t sim_start = 0;
    std::uint64_t sim_end = 0;
    std::uint64_t render_submit_start = 0;
    std::uint64_t render_submit_end = 0;
    std::uint64_t present_start = 0;
    std::uint64_t present_end = 0;
    std::uint64_t driver_start = 0;
    std::uint64_t driver_end = 0;
    std::uint64_t os_queue_start = 0;
    std::uint64_t os_queue_end = 0;
    std::uint64_t gpu_render_start = 0;
    std::uint64_t gpu_render_end = 0;
};

// Latencia del PC (la "PC Latency" de Reflex: de leer la entrada a que el
// frame termina en la GPU y se presenta) y por donde se va, en ms.
struct LatencyBreakdown {
    float pc_latency_ms = 0.0f;  // entrada (o inicio de la simulacion) -> lo ultimo de render / presentacion
    float simulation_ms = 0.0f;
    float render_submit_ms = 0.0f;
    float present_ms = 0.0f;
    float driver_ms = 0.0f;
    float os_queue_ms = 0.0f;
    float gpu_ms = 0.0f;
    std::size_t samples = 0;
};

// Un frame de Reflex -> sus tiempos. false si el frame no esta completo (sin
// inicio, o sin el final del render en la GPU: aun en vuelo) o los tiempos
// no tienen sentido.
bool reflexBreakdown(const ReflexFrameTimes& t, LatencyBreakdown& out);
// Media movil (exponencial, 1/8 por muestra; la primera entra entera).
void accumulateBreakdown(LatencyBreakdown& average, const LatencyBreakdown& sample);
// (Revision) Una consulta de Reflex (vkGetLatencyTimingsNV; la lista puede
// venir en cualquier orden): los frames posteriores a `last_reported` ya
// terminados en la GPU, en orden de presentID, a la media `average` y su
// latencia del PC (ms) a `samples`. Los que siguen en vuelo no cuentan y se
// miden en la siguiente consulta. Devuelve el ultimo presentID medido (o
// `last_reported` si ninguno). Ordena `frames`.
std::uint64_t accumulateReflexReport(std::vector<ReflexFrameTimes>& frames, std::uint64_t last_reported,
                                     LatencyBreakdown& average, std::vector<float>& samples);

// Medida de la latencia: desde que empieza el frame (antes de leer la
// entrada) hasta que se presenta (o, sin present_wait, hasta que la GPU lo
// termina). Media de las ultimas kWindow muestras y la ultima.
class LatencyMeter {
public:
    static constexpr std::size_t kWindow = 64;
    using Clock = std::chrono::steady_clock;

    // Empieza el frame con este id de presentacion.
    void frameStarted(std::uint64_t id, Clock::time_point when);
    // El frame `id` ya se presento (o termino) en `when`. Devuelve false si
    // no se conocia su comienzo (ids viejos, saltos).
    bool frameFinished(std::uint64_t id, Clock::time_point when);
    // Muestra externa (los tiempos que da Reflex), en ms.
    void addSample(float ms);
    float averageMs() const;
    float lastMs() const { return last_ms_; }
    std::size_t samples() const { return count_; }
    void reset();

private:
    struct Start {
        std::uint64_t id = 0;
        Clock::time_point when{};
    };
    std::array<Start, 16> starts_{};
    std::array<float, kWindow> window_{};
    std::size_t next_ = 0;
    std::size_t count_ = 0;
    float last_ms_ = 0.0f;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_DISPLAY_OUTPUT_H
