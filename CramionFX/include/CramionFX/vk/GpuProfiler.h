#ifndef CRAMION_VK_GPU_PROFILER_H
#define CRAMION_VK_GPU_PROFILER_H

#include "CramionFX/vk/VulkanCommon.h"

#include <cstdint>
#include <string>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Cuanto tarda en la GPU cada pasada del frame, con timestamps de Vulkan.
//
//   begin(cmd, frame)          al empezar a grabar el frame
//   mark(cmd, frame, "SSAO")   al terminar cada pasada: el tiempo desde la
//                              marca anterior se atribuye a "SSAO"
//   collect(frame)             despues de esperar la fence de ese hueco:
//                              lee los tiempos (ya terminados) y los promedia
//
// Cada hueco de frame en vuelo tiene su tramo de consultas, asi que leer no
// bloquea nunca a la GPU. Los tiempos son una media exponencial (~1 s) para
// que se puedan leer sin que salten.
struct GpuTiming {
    std::string name;
    float milliseconds = 0.0f;
};

// Lo que dibuja un trozo de una pasada (countBegin .. countEnd): solo para medir.
struct GpuCount {
    std::string name;
    std::uint64_t triangles = 0;  // los que llegan al recorte
    std::uint64_t drawn = 0;      // los que salen de el
    std::uint64_t pixels = 0;     // los que pasan por su shader (con los que luego tapa otro)
};

class GpuProfiler {
public:
    static constexpr std::uint32_t kMaxMarks = 64;

    void create(const VulkanDevice& device, std::uint32_t frames_in_flight);
    void destroy();

    bool supported() const { return supported_; }

    void begin(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    void mark(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const char* name);
    // Triangulos y pixeles de lo que se grabe entre las dos (en el mismo buffer de
    // comandos). Una cosa cada vez.
    void countBegin(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const char* name);
    void countEnd(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    const std::vector<GpuCount>& lastCounts() const { return last_counts_; }
    // true si habia resultados nuevos de ese hueco (se grabo con begin()).
    bool collect(std::uint32_t frame);

    // Pasadas en el orden del frame, en milisegundos (medias).
    const std::vector<GpuTiming>& timings() const { return timings_; }
    float totalMilliseconds() const { return total_ms_; }
    // El total de lo ultimo recogido, sin media (VR: el de un ojo).
    float lastTotalMilliseconds() const { return last_total_ms_; }
    // Las pasadas de lo ultimo recogido, sin media (solo las que se grabaron
    // ese frame). Para medir: la media tarda cientos de frames en olvidar lo
    // caro de los primeros (cascadas, rayos que se construyen...).
    const std::vector<GpuTiming>& lastTimings() const { return last_timings_; }

private:
    struct FrameMarks {
        std::vector<const char*> names;  // una por mark() (la primera marca es begin)
        std::vector<const char*> counts;  // una por countBegin()
        bool recorded = false;
        bool counting = false;
    };
    static constexpr std::uint32_t kMaxCounts = 16;

    vk::raii::QueryPool pool_{nullptr};
    vk::raii::QueryPool count_pool_{nullptr};  // (solo si la tarjeta sabe contarlos)
    std::vector<GpuCount> last_counts_;
    std::vector<FrameMarks> frames_;
    std::vector<GpuTiming> timings_;
    std::vector<GpuTiming> last_timings_;
    float total_ms_ = 0.0f;
    float last_total_ms_ = 0.0f;
    double period_ns_ = 1.0;
    std::uint64_t valid_mask_ = ~0ull;
    bool supported_ = false;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_GPU_PROFILER_H
