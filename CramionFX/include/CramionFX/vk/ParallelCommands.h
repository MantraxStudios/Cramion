#ifndef CRAMION_VK_PARALLEL_COMMANDS_H
#define CRAMION_VK_PARALLEL_COMMANDS_H

// Grabar una pasada entre varios hilos (v42).
//
// Con miles de dibujos a la vista, las ordenes de la geometria y de las cascadas
// costaban 2-4 ms del hilo principal en cada frame. Aqui se reparten en tramos:
// cada hilo graba el suyo en un command buffer secundario y el principal los
// ejecuta en el orden de siempre. La GPU recibe lo mismo y en el mismo orden.
//
//   commands.record(cmd, info, target, pieces, [&](const vk::raii::CommandBuffer& out, std::size_t piece) {
//       // viewport, scissor, pipeline y sets: un secundario no hereda nada
//   });
//
// - record() abre y cierra la pasada (dynamic rendering). Dentro solo puede haber
//   secundarios: lo demas de esa misma pasada va antes o despues, con la pasada en
//   suspenso (eSuspending y eResuming en info.flags), sin volver a cargar ni a
//   guardar nada entre medias.
// - Cada tramo tiene su command pool en cada frame en vuelo: ninguno se toca desde
//   dos hilos. begin() los vacia cuando la GPU ya acabo con ese frame.
// - Sin dynamic rendering nativo (moviles antiguos) o sin hilos, pieces() dice 1 y
//   quien llama graba como siempre.

#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

class ParallelCommands {
public:
    // Formatos de los destinos de la pasada (los hereda cada secundario).
    struct Target {
        std::array<vk::Format, 8> colors{};
        std::uint32_t color_count = 0;
        vk::Format depth = vk::Format::eUndefined;
    };
    using Body = std::function<void(const vk::raii::CommandBuffer& out, std::size_t piece)>;

    void create(const VulkanDevice& device);
    void destroy();

    // La fence de ese frame en vuelo ya se espero: sus secundarios se reutilizan.
    void begin(std::uint32_t frame);

    // En cuantos tramos partir `items` elementos, de al menos `grain` cada uno (1:
    // no merece la pena o no se puede).
    std::size_t pieces(std::size_t items, std::size_t grain) const;
    // Donde empieza el tramo `piece` de `pieces` (el final es donde empieza el que sigue).
    static std::size_t firstOf(std::size_t items, std::size_t pieces, std::size_t piece) {
        return items * piece / pieces;
    }

    void record(const vk::raii::CommandBuffer& cmd, const vk::RenderingInfo& info, const Target& target,
                std::size_t pieces, const Body& body);

    void setEnabled(bool on) { enabled_ = on; }
    bool enabled() const { return enabled_; }

private:
    // Uno por tramo y frame en vuelo.
    struct Lane {
        vk::raii::CommandPool pool{nullptr};
        std::vector<vk::raii::CommandBuffer> buffers;
        std::size_t used = 0;
    };
    const VulkanDevice* device_ = nullptr;
    std::array<std::vector<Lane>, kMaxFramesInFlight> lanes_;
    std::vector<vk::CommandBuffer> recorded_;
    std::uint32_t frame_ = 0;
    bool enabled_ = true;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_PARALLEL_COMMANDS_H
