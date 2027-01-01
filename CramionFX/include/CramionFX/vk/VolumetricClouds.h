#ifndef CRAMION_VK_VOLUMETRIC_CLOUDS_H
#define CRAMION_VK_VOLUMETRIC_CLOUDS_H

#include "CramionFX/core/Math.h"
#include "CramionFX/vk/CloudNoise.h"
#include "CramionFX/vk/IblProbe.h"
#include "CramionFX/vk/ComputePass.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/VulkanImage.h"

#include <cstdint>
#include <vector>

namespace cramion::gfx {

class VulkanDevice;

// Nubes volumetricas (componente Sky).
struct CloudSettings {
    float coverage = 0.45f;
    float density = 1.0f;
    float type = 0.45f;         // 0 estratos .. 0.5 cumulos .. 1 cumulonimbos
    float bottom = 1500.0f;     // m
    float thickness = 2800.0f;  // m
    float wind_speed = 10.0f;   // m/s
    float wind_direction = 30.0f;  // grados
    bool shadows = true;
    float shadow_strength = 0.85f;
};

// Los ajustes de las nubes en un cuadro. Debe coincidir con CloudFrame de
// cloud_frame.glsl (std140).
struct GpuCloudFrame {
    core::Vec4 to_light{};        // xyz = hacia la luz direccional, w = altura de la escena en y = 0 (m)
    core::Vec4 light_coverage{};  // rgb = su radiancia, a = cobertura (0..1)
    core::Vec4 params{};          // x = muestra del ruido, y = densidad, zw = origen del mundo + viento xz (m, mod 168 km)
    core::Vec4 layer{};           // x = base (m), y = cima (m), z = tipo, w = pasos por rayo
    core::Vec4 slant{};           // xy = inclinacion de la cima (m), z = perspectiva aerea, w = fuerza de la sombra
    core::Vec4 shadow{};          // xy = centro de los mapas de sombra, z = lado del cercano, w = lado del lejano (m)
    core::Vec4 flash{};           // rayo: xyz = donde cayo, w = brillo del destello
    core::Vec4 sizes{};           // xy = texeles que se trazan, zw = texeles del resultado
    core::Vec4 pattern{};         // xy = texel que toca de cada bloque, z = lado del bloque, w = 1 si hay historia
    core::Vec4 drift{};           // xyz = lo que han andado las nubes desde el cuadro anterior (m), w = peso minimo de lo nuevo
    core::Vec4 sun_low{};         // rgb = radiancia de la luz a la altura de la base
    core::Vec4 sun_high{};        // rgb = y a la de la cima
};
static_assert(sizeof(GpuCloudFrame) == 192, "GpuCloudFrame debe coincidir con cloud_frame.glsl");

// Nubes volumetricas: una capa entre la base y la cima que diga el Sky, con la
// profundidad de la escena (una montana se mete en ellas, la camara las
// atraviesa y desde arriba el suelo queda debajo). Tres pasadas de computo:
//
//   cloud_shadow.comp   la sombra que echan: dos mapas del suelo alrededor de la
//                       camara (16 y 128 km), con la altura de la nube para
//                       que lo que asoma por encima quede al sol.
//   cloud_trace.comp    un rayo por cada bloque de 2x2 texeles de la imagen a
//                       media resolucion; cada cuadro, otro de los cuatro.
//   cloud_resolve.comp  junta esos rayos con los cuadros anteriores, llevados a
//                       donde esta cada nube ahora.
//
// Y dos mas para todo lo que ve el cielo sin mirarlo:
//
//   cloud_dome.comp     el cielo nublado en todas direcciones, en dos capas mas del
//                       mapa de sombras (cloudDome, cloud_layer.glsl): lo reflejan
//                       el agua y los rayos. Si no hay ni agua ni rayos, mas
//                       despacio (solo hace falta para la luz ambiente).
//   cloud_light.comp    la luz ambiente de ese cielo: lo que ponen y quitan las
//                       nubes, sumado a los armonicos de IblProbe que lee todo el
//                       mundo, y la media de todo el cielo (cloudDomeMean).
//
// El resultado (result()) son dos capas que lee cloud_layer.glsl: la luz y lo
// que dejan ver, y a que distancia estan. Lo usan la iluminacion, el agua, lo
// transparente y el path tracing.
//
// Las vistas aisladas (sonda, Render Textures, el segundo ojo de VR) no tienen
// historia: trazan todos los texeles (la sonda, uno de cada cuatro) y no tocan
// la de la vista principal.
//
// En el modo compatible (moviles), lo mismo con menos: la imagen a un tercio,
// menos pasos por rayo y hacia la luz, las sombras en el doble de cuadros y sin
// el cielo en todas direcciones ni su luz (la ambiente es la del cielo despejado,
// mas gris segun la cobertura, como antes).
class VolumetricClouds {
public:
    static constexpr std::uint32_t kShadowSize = 512;
    static constexpr std::uint32_t kSmokeShadowLayer = 4;  // la sombra del humo de los fuegos (cloud_layer.glsl)
    static constexpr float kShadowNear = 16000.0f;   // m: lado del mapa cercano (31 m por texel)
    static constexpr float kShadowFar = 128000.0f;   // m: lado del lejano (250 m por texel)
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;
    // Lo que da la vuelta el ruido (m): todas sus escalas lo dividen.
    static constexpr double kPeriod = 168000.0;

    // Lo que pone el renderizador en cada vista (updateUniforms).
    struct View {
        core::Vec3 to_light{0.0f, 1.0f, 0.0f};
        core::Vec3 light_radiance{};
        core::Vec3 to_sun{0.0f, 1.0f, 0.0f};  // el sol de verdad (to_light no baja de unos grados)
        core::Vec3 camera{};
        double world_origin[3] = {0.0, 0.0, 0.0};
        double wind_offset[2] = {0.0, 0.0};  // lo que ha avanzado el viento (m)
        core::Vec4 flash{};
        float aerial = 0.0f;       // perspectiva aerea (0 = no)
        float delta = 0.0f;        // s desde el cuadro anterior
        int steps = 128;           // pasos por rayo (palanca Clouds)
        int shadow_interval = 1;   // 1..4: la sombra se rehace entera cada 0,13 s por este numero
        bool active = false;       // hay nubes que dibujar en esta vista
        bool dome = false;         // algo refleja el cielo (agua, trazado de rayos): se rehace mas deprisa
        bool isolated = false;     // sin historia (sonda, Render Texture)
        bool probe = false;        // cara de la sonda de reflexion
        bool second_eye = false;   // VR: la sombra ya la dibujo el primero
    };

    void create(const VulkanDevice& device, std::uint32_t frames_in_flight);
    void destroy();
    // Imagenes de `half` texeles (media resolucion interna; en los moviles,
    // menos). Con la GPU parada.
    void resize(const VulkanDevice& device, vk::Extent2D half);
    // Los descriptores de un cuadro, tras crear o rehacer las imagenes. `sky`: la
    // luz ambiente a la que se suman las nubes.
    void bind(const VulkanDevice& device, std::uint32_t frame, vk::Buffer camera, vk::DeviceSize camera_size,
              const VulkanImage& depth, const VulkanImage& sky_lut, const IblProbe& sky);

    // Los datos de esta vista a su buffer. Devuelve lo que lee cloudShadow():
    // xy = centro de los mapas, z = lado del cercano (0 = sin sombra), w = lejano.
    core::Vec4 update(std::uint32_t frame, const CloudSettings& settings, const View& view);
    // Sombra, rayos y resultado. La profundidad ya tiene que estar como
    // textura. Deja las imagenes listas para cualquier pasada.
    void record(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, const VulkanImage& depth);

    // La historia ya no vale (corte de camara, escena nueva).
    void invalidateHistory() { history_valid_ = false; }
    bool historyValid() const { return history_valid_; }
    // El origen del mundo se ha movido: los mapas de sombra estan en las
    // coordenadas viejas (se rehacen); la historia es de pantalla y sigue
    // valiendo si valia (`keep_history`).
    void shiftOrigin(bool keep_history) {
        history_valid_ = keep_history;
        shadow_valid_ = false;
    }

    // La luz ambiente de esta vista (los armonicos de IblProbe) ya lleva las nubes:
    // quien la agrisaba segun la cobertura no tiene que hacerlo. Tras update().
    bool lightsSky() const { return light_on_; }

    const VulkanImage& result() const { return result_; }
    const VulkanImage& shadow() const { return shadow_; }
    // Su ruido 3D y el ruido azul, para quien dibuja otros volumenes (FireVolumes).
    const CloudNoise& noise() const { return noise_; }
    vk::ImageView blueNoise() const { return *blue_noise_.view; }
    // Siempre en este layout (las escribe un compute y las lee cualquiera).
    static constexpr vk::ImageLayout kLayout = vk::ImageLayout::eGeneral;

private:
    struct Texture2D {
        vk::raii::DeviceMemory memory{nullptr};
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
    };
    void createBlueNoise(const VulkanDevice& device);

    CloudNoise noise_;
    Texture2D blue_noise_;
    vk::raii::Sampler point_sampler_{nullptr};
    vk::raii::Sampler repeat_point_sampler_{nullptr};
    ComputePass trace_pass_;
    ComputePass resolve_pass_;
    ComputePass shadow_pass_;
    ComputePass dome_pass_;
    ComputePass light_pass_;
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> trace_sets_;
    std::vector<vk::raii::DescriptorSet> resolve_sets_;
    std::vector<vk::raii::DescriptorSet> shadow_sets_;
    std::vector<vk::raii::DescriptorSet> dome_sets_;
    std::vector<vk::raii::DescriptorSet> light_sets_;
    std::vector<VulkanBuffer> buffers_;

    VulkanImage traced_;   // los rayos de este cuadro (2 capas)
    VulkanImage result_;   // lo que se compone (2 capas)
    VulkanImage history_;  // el resultado anterior de la vista principal
    VulkanImage shadow_;   // capas: sombra cerca y lejos, el cielo en todas direcciones, nitido y borroso, y la sombra del humo (FireVolumes)

    // --- Lo decidido en update() para grabar esta vista ---
    bool active_ = false;
    bool keep_history_ = false;   // esta vista deja su resultado como historia
    bool shadow_active_ = false;
    // Filas de los mapas de sombra que tocan en esta vista, y las del cuadro siguiente.
    std::uint32_t shadow_first_ = 0;
    std::uint32_t shadow_rows_ = 0;
    std::uint32_t shadow_next_ = 0;
    float shadow_owed_ = 0.0f;   // las que se deben por el tiempo que ha pasado
    // Lo mismo del cielo en todas direcciones.
    std::uint32_t dome_first_ = 0;
    std::uint32_t dome_rows_ = 0;
    std::uint32_t dome_next_ = 0;
    float dome_owed_ = 0.0f;
    core::Vec4 dome_from_{};     // xyz = desde donde se mira (escena), w = cuanto manda lo nuevo
    bool dome_clear_ = false;    // ya no hay nubes: se borra una vez
    // La luz ambiente con nubes.
    vk::Buffer irradiance_{};                   // el de IblProbe
    vk::PipelineStageFlags2 irradiance_readers_{};
    bool light_on_ = false;      // la de esta vista las lleva
    bool light_due_ = false;     // y hay que ponerlas en este cuadro
    bool light_shown_ = false;   // las lleva ahora mismo el buffer
    float light_follow_ = 0.0f;  // cuanto manda lo de ahora (1 = todo)
    float light_shadows_ = 0.0f;
    vk::Extent2D trace_extent_{};

    // --- La vista principal ---
    bool history_valid_ = false;
    std::uint32_t view_index_ = 0;
    double last_wind_[2] = {0.0, 0.0};
    float slant_[2] = {0.0f, 0.0f};         // cuanto se inclinan las cimas (m)
    float slant_target_[2] = {0.0f, 0.0f};  // y lo que pide el viento
    bool slant_ready_ = false;
    bool shadow_valid_ = false;
    core::Vec4 shadow_drawn_{};
    bool dome_valid_ = false;                // esta entero y al dia
    bool dome_drawn_ = false;                // la imagen dice que hay nubes
    double dome_place_[2] = {0.0, 0.0};      // donde estaba la camara (mundo, m)
    std::uint32_t dome_hurry_ = 0;           // filas que quedan por rehacer deprisa
    bool light_ready_ = false;               // hay una luz anterior de la que seguir
    // Lo que decide como se ven: si cambia de golpe, el cielo se rehace deprisa.
    struct Look {
        core::Vec3 to_light{};
        core::Vec3 light{};
        float shape[5] = {};
    };
    static bool jumped(const Look& a, const Look& b);
    Look look_{};
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_VOLUMETRIC_CLOUDS_H
