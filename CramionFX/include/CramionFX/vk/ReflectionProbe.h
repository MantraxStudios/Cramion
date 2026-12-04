#ifndef CRAMION_VK_REFLECTION_PROBE_H
#define CRAMION_VK_REFLECTION_PROBE_H

#include "CramionFX/vk/ComputePass.h"
#include "CramionFX/vk/ReflectionProbeSet.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"

#include <array>
#include <cstdint>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Sonda de reflexion de la escena, como la "Sphere Reflection Capture" de
// Unreal: un cubo con lo que se ve desde un punto (paredes, columnas, suelo,
// ventanas), no solo el cielo. Es lo que se refleja donde el SSR no encuentra
// nada: lo que queda fuera de la pantalla o detras de la camara (un espejo o
// un suelo pulido visto de frente).
//
// El renderizador dibuja la escena entera desde la sonda, una cara del cubo
// por frame, y copia cada imagen aqui (recordFaceCopy). Con las seis caras,
// recordPrefilter hace los mips de la captura y la prefiltra por rugosidad
// (probe_prefilter.comp) en el cubo que lee la iluminacion.
//
// El alfa guarda la distancia de la sonda a lo que se ve en cada direccion:
// con ella lighting.frag corrige el paralaje (lo que se refleja depende de
// donde esta el punto que refleja, no solo de la direccion).
//
// Hay dos cubos prefiltrados: cada captura nueva se escribe en el que no se
// esta mostrando y la iluminacion funde uno con otro, sin saltos.
class ReflectionProbe {
public:
    static constexpr std::uint32_t kCaptureSize = 256;
    static constexpr std::uint32_t kCaptureMips = 9;  // 256 -> 1
    // Mismo tamano y niveles que el IBL del cielo: la iluminacion elige el
    // mip con la misma formula para los dos.
    static constexpr std::uint32_t kSize = 128;
    static constexpr std::uint32_t kMips = 6;
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;
    static constexpr std::uint32_t kCubeCount = 2;

    void create(const VulkanDevice& device);
    void destroy();

    // Copia el cuadrado `region` de `source` (en layout de origen de copia) a
    // la cara `face` de la captura. El render tiene la X al reves que las
    // caras de un cubo, asi que la copia la invierte.
    void recordFaceCopy(const vk::raii::CommandBuffer& cmd, vk::Image source,
                        const vk::Rect2D& region, std::uint32_t face) const;

    // Con las seis caras copiadas: mips de la captura y prefiltrado en el
    // cubo `cube`. Al terminar queda listo para leerse en los fragment shaders.
    void recordPrefilter(const vk::raii::CommandBuffer& cmd, std::uint32_t cube) const;

    // Lo que ve la sonda, en la CPU: la distancia (alfa) de un nivel pequeno
    // del cubo. Con ella el renderizador sabe si la camara se ha ido a donde la
    // sonda no ve (otra habitacion) y la recaptura sin esperar a que se pare.
    static constexpr std::uint32_t kDistanceMip = 2;  // 32 x 32 por cara
    static constexpr std::uint32_t kDistanceSize = kSize >> kDistanceMip;
    // Copia las distancias del cubo `cube` (ya prefiltrado, tras
    // recordPrefilter) al buffer de lectura.
    void recordDistanceReadback(const vk::raii::CommandBuffer& cmd, std::uint32_t cube) const;
    // Las de la ultima recordDistanceReadback, cuando su command buffer ya
    // termino: 6 caras x kDistanceSize^2 (orden de las caras de Vulkan), en
    // metros. Vacio si no hay buffer.
    void readDistances(std::vector<float>& out) const;
    // Distancia en la direccion (x, y, z) (no hace falta normalizarla) de una
    // tabla de readDistances: la mayor de una ventana pequena alrededor (lo
    // estrecho, como una persona delante, no tapa), de (2 * half_window + 1)^2
    // direcciones separadas un texel. < 0 si la tabla no vale.
    static float distanceToward(const std::vector<float>& distances, float x, float y, float z,
                                int half_window = 2);

    const vk::raii::ImageView& view(std::uint32_t cube) const { return cubes_[cube].view; }
    const vk::raii::Sampler& sampler() const { return sampler_; }

    // --- Sondas colocadas (ReflectionProbeSet.h) ---
    // Horneado: con las seis caras copiadas (recordFaceCopy), prefiltra la
    // captura a un cubo aparte (no toca los dos de la camara) y copia todos
    // sus mips al buffer de lectura. readBake, cuando su fence haya acabado:
    // kSize, kMips, RGBA16F (BakedReflectionCube::texels).
    void recordBakePrefilter(const vk::raii::CommandBuffer& cmd) const;
    bool readBake(std::vector<std::uint16_t>& texels) const;

    // Array de cubos que lee la iluminacion (binding 31 de lighting.frag):
    // una capa por cubo horneado, en el orden de `cubes` (los que no tienen
    // kSize y kMips quedan en negro). Sin cubos, una capa en negro. Espera a
    // la GPU (submitOneTime): solo al cargar o al hornear. Sin imageCubeArray
    // (o en el modo compatible) no hay array: placedSupported() = false.
    void uploadPlacedCubes(const VulkanDevice& device, const std::vector<const BakedReflectionCube*>& cubes);
    bool placedSupported() const { return *placed_.view != VK_NULL_HANDLE; }
    const vk::raii::ImageView& placedView() const { return placed_.view; }
    std::uint32_t placedLayers() const { return placed_layers_; }

    // Modo compatible (Vulkan 1.0, movil): sin array de cubos ni texturas
    // libres en la iluminacion. Cada horneado es un cubo suelto y la
    // iluminacion lee uno por frame en el hueco de reflection_probe_0 (la
    // sonda de la camara no existe en ese modo): VulkanRenderer elige cual
    // (pickSinglePlacedProbe) y cambia ese descriptor del set del frame.
    // Mismo orden que `cubes`; los que no valen se quedan sin vista
    // (singleValid false: no se eligen). Espera a la GPU, como uploadPlacedCubes.
    void uploadSingleCubes(const VulkanDevice& device, const std::vector<const BakedReflectionCube*>& cubes);
    bool singleSupported() const { return single_mode_; }
    std::uint32_t singleCount() const { return static_cast<std::uint32_t>(singles_.size()); }
    bool singleValid(std::uint32_t i) const { return i < singles_.size() && *singles_[i].view != VK_NULL_HANDLE; }
    const vk::raii::ImageView& singleView(std::uint32_t i) const { return singles_[i].view; }

private:
    struct Image {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
    };

    static Image createImage(const VulkanDevice& device, const vk::ImageCreateInfo& info);

    // Captura: nivel 0 con las caras, el resto para el filtrado.
    Image capture_;
    vk::raii::ImageView capture_view_{nullptr};

    // Cubos prefiltrados que lee la iluminacion.
    struct Cube {
        Image image;
        vk::raii::ImageView view{nullptr};
        std::vector<vk::raii::ImageView> mip_views;  // array 2D por mip (escritura)
        std::vector<vk::raii::DescriptorSet> prefilter_sets;  // uno por mip
    };
    // El pool debe sobrevivir a los sets de los cubos: se declara antes.
    vk::raii::DescriptorPool pool_{nullptr};
    std::array<Cube, kCubeCount> cubes_;

    vk::raii::Sampler sampler_{nullptr};
    ComputePass prefilter_pass_;
    // Distancias de la ultima captura para la CPU (visible y coherente).
    VulkanBuffer distance_readback_;

    // Sondas colocadas: cubo del horneado (con sus sets de prefiltrado, del
    // mismo pool), su lectura y el array de cubos de la iluminacion.
    Cube bake_cube_;
    VulkanBuffer bake_readback_;
    struct PlacedArray {
        Image image;
        vk::raii::ImageView view{nullptr};
    };
    PlacedArray placed_;
    std::uint32_t placed_layers_ = 0;
    // Modo compatible: un cubo por horneado (uploadSingleCubes).
    std::vector<PlacedArray> singles_;
    bool single_mode_ = false;
    // Imagen con `layers` cubos (6 * layers capas, kSize, kMips) y su vista
    // (`view_type`: eCubeArray o eCube) con los cubos que valen subidos y el
    // resto en negro, lista para leerse.
    static PlacedArray makeCubeImage(const VulkanDevice& device, std::uint32_t layers, vk::ImageViewType view_type,
                                     const std::vector<const BakedReflectionCube*>& cubes);

    void createCube(const VulkanDevice& device, Cube& cube, const vk::ImageCreateInfo& info,
                    const vk::ImageViewCreateInfo& view_info);
    void recordPrefilterInto(const vk::raii::CommandBuffer& cmd, const Cube& target) const;
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_REFLECTION_PROBE_H
