#ifndef CRAMION_VK_SHADOW_MAP_H
#define CRAMION_VK_SHADOW_MAP_H

#include "CramionFX/scene/ShadowCascades.h"
#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/VulkanImage.h"

namespace cramion::gfx {

class VulkanDevice;

// Recursos del mapa de sombras en cascada: un array de imagenes de
// profundidad, una capa por cascada, y el muestreador de comparacion con el
// que el shader de iluminacion las lee.
//
// El muestreador tiene `compareEnable`: la GPU compara la profundidad pedida
// contra la guardada y devuelve el resultado ya filtrado bilinealmente. Eso da
// un PCF de 2x2 gratis en hardware, sobre el que el shader anade mas muestras.
//
// A diferencia del G-buffer, su resolucion no depende de la ventana.
class ShadowMap {
public:
    // Resolucion por cascada: la elige el perfil de hardware (FrameBudget.h:
    // 1536 en un PC de gama baja = 36 MB; 6144 en Ultra = 4 x 6144^2 x 4 bytes
    // = 576 MB) o el usuario. En un mundo de bloques de un metro los bordes se
    // notan: con 2048 las cascadas lejanas tienen texeles de 6-14 cm, con
    // 6144 de 0.5-4.7 cm.
    static constexpr std::uint32_t kDefaultResolution = 4096;

    // `far_layer`: una capa mas (scene::kFarShadowLayer) con las sombras
    // lejanas, partida en 2 x 2 cuartos (ShadowCascades.h).
    void create(const VulkanDevice& device, std::uint32_t resolution = kDefaultResolution, bool far_layer = false);
    std::uint32_t resolution() const { return resolution_; }
    bool hasFarLayer() const { return depth_.layers() > scene::kFarShadowLayer; }
    // Lado de cada cuarto de la capa lejana, en texeles.
    std::uint32_t farTileSize() const { return resolution_ / 2; }
    void destroy();

    const VulkanImage& image() const { return depth_; }
    const vk::raii::Sampler& sampler() const { return sampler_; }
    // Sin comparacion (la profundidad guardada tal cual): la busqueda de lo
    // que tapa de las sombras suaves (PCSS) en lighting.frag.
    const vk::raii::Sampler& rawSampler() const { return raw_sampler_; }

    // Vista de una cascada concreta, para renderizar en ella.
    const vk::raii::ImageView& cascadeView(std::uint32_t cascade) const {
        return depth_.layerView(cascade);
    }

    // Cache de lo estatico (como los "cached shadow maps" de Unreal): la
    // misma cascada sin los actores animados. Con animados dentro, cada frame
    // se copia al mapa y encima se dibujan solo ellos; sin animados lo
    // estatico se dibuja directo al mapa (sin copia). Lo estatico (hierba,
    // terreno) se redibuja por turnos o cuando algo estatico cambia. Sin ella (mapas de
    // mas de 4096, por la VRAM), un personaje animado obligaba a redibujar
    // todo lo que cubre la cascada cada frame.
    //
    // Solo existe mientras hace falta (VulkanRenderer la crea cuando hay
    // personajes animados que proyectan sombra y la suelta tras un rato sin
    // ninguno): en una escena estatica no sirve de nada y duplicaba la
    // memoria del mapa.
    bool canCacheStatic() const { return resolution_ <= 4096; }
    void createStaticCache(const VulkanDevice& device);
    void destroyStaticCache() { static_.destroy(); }
    // La saca (queda sin cache) para retirarla sin parar la GPU: ningun set la
    // apunta, solo copias y el adjunto de las cascadas de frames en vuelo.
    VulkanImage takeStaticCache() {
        VulkanImage taken = std::move(static_);
        static_ = VulkanImage{};
        return taken;
    }
    bool hasStaticCache() const { return static_.isValid(); }
    const VulkanImage& staticImage() const { return static_; }
    const vk::raii::ImageView& staticCascadeView(std::uint32_t cascade) const { return static_.layerView(cascade); }

    // Un cuarto de la capa lejana, aparte: un nivel que se rehace a trozos, en varios
    // frames, sin tocar el que se esta leyendo (VulkanRendererFarShadows.cpp).
    bool createFarWork(const VulkanDevice& device);
    bool hasFarWork() const { return far_work_.isValid(); }
    const VulkanImage& farWork() const { return far_work_; }

    vk::Format format() const { return depth_.format(); }
    vk::Extent2D extent() const { return vk::Extent2D{resolution_, resolution_}; }
    bool isValid() const { return depth_.isValid(); }

private:
    std::uint32_t resolution_ = kDefaultResolution;
    VulkanImage depth_;
    VulkanImage static_;
    VulkanImage far_work_;
    vk::raii::Sampler sampler_{nullptr};
    vk::raii::Sampler raw_sampler_{nullptr};
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_SHADOW_MAP_H
