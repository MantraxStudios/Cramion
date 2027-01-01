#ifndef CRAMION_SCENE_SCENE_H
#define CRAMION_SCENE_SCENE_H

#include "CramionFX/anim/Animator.h"
#include "CramionFX/asset/Model.h"
#include "CramionFX/scene/Camera.h"
#include "CramionFX/scene/Light.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cramion::dm {
class Input;
}

namespace cramion::scene {

// Instancia animada de un modelo: donde esta y en que punto de su animacion.
// El modelo (malla, esqueleto, clips) se comparte entre instancias.
struct Actor {
    std::uint32_t model = 0;  // Indice en Scene::models().
    // Identidad estable entre frames (CramionCore: la entidad + 1; 0 = sin
    // identidad, se usa su posicion en la lista). El renderizador sigue con
    // ella lo que se movio, entro o salio aunque cambie el orden de la lista.
    std::uint64_t id = 0;
    // v42: sube (a un numero que no se repite) cada vez que cambia algo de
    // este actor; con el mismo numero que la ultima vez, el renderizador se
    // queda con lo que ya preparo para el. 0 = quien lo rellena no lo lleva:
    // se mira entero en cada frame.
    std::uint64_t revision = 0;
    core::Mat4 transform = core::Mat4::identity();
    anim::Animator animator;

    // Esfera que envuelve al actor en cualquier pose, en el mundo. Sirve para
    // saber que sombras de luces locales hay que redibujar cuando se mueve.
    core::Vec3 bounds_center{};
    float bounds_radius = 0.0f;

    // Sombras (MeshRenderer): proyecta sombra, y "solo sombras" (invisible
    // para la camara, pero su sombra se ve).
    bool cast_shadows = true;
    bool shadows_only = false;

    // Capas de render (MeshRenderer.render_layers, bit i = capa i): la camara
    // lo dibuja si comparte alguna con su culling mask; cada luz, su sombra si
    // comparte alguna con su shadow_layers. Por defecto la capa 0.
    std::uint32_t layers = 1u;

    // Lightmap horneado (BakedLighting de CramionCore): capa del atlas (-1 =
    // sin lightmap) y escala (xy) y desplazamiento (zw) de su rectangulo en
    // esa capa. Solo vale si su modelo tiene UV de lightmap.
    std::int32_t lightmap_layer = -1;
    core::Vec4 lightmap_scale_offset{1.0f, 1.0f, 0.0f, 0.0f};

    // Parametros por instancia (MeshRenderer): rgb = tinte del color base
    // (lineal, 0..1), a = opacidad; y la escala de su emision. Van en el
    // registro de su hueco del buffer de huesos (GpuLightmapRecord): no
    // cambian el lote ni el material.
    core::Vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    float emission_scale = 1.0f;
    // false: los decals no lo pintan (personajes bajo el indicador de un area).
    bool receive_decals = true;
    // Con opacidad < 1, fundido suave (mezcla alfa en la pasada de los
    // transparentes) en lugar de la disolucion por tramado (MeshRenderer.smooth_fade).
    bool smooth_fade = false;
    // Datos propios de la instancia (MeshRenderer.instance_data): los lee el
    // .crshader con INSTANCE_DATA(0) e INSTANCE_DATA(1).
    core::Vec4 instance_data[2]{};
    // Pesos finales de las formas de mezcla de su modelo (uno por
    // ModelData::blend_shapes: animacion, script e Inspector ya juntos; ver
    // RenderSync). Vacio o todos 0 = la malla base, sin coste: el
    // renderizador solo deforma (morph.comp) las instancias con algun peso.
    std::vector<float> blend_weights;
    bool hasInstanceData() const {
        for (const core::Vec4& d : instance_data) {
            if (d.x != 0.0f || d.y != 0.0f || d.z != 0.0f || d.w != 0.0f) return true;
        }
        return false;
    }
    bool hasInstanceParams() const {
        return tint.x != 1.0f || tint.y != 1.0f || tint.z != 1.0f || tint.w != 1.0f || emission_scale != 1.0f ||
               !receive_decals || hasInstanceData() || vertex_color;
    }
    // El color de vertice del modelo por el color base de sus materiales
    // (MeshRenderer.vertex_color; bit kFlagVertexColor de su registro).
    bool vertex_color = false;
};

// Escena: los modelos cargados, la camara y una unica luz direccional (el
// sol de dia, la luna de noche) con su cielo.
//
// Es la capa que el renderizador consulta cada frame; no conoce Vulkan.
class Scene {
public:
    // Coloca la luz y deja la camara en el origen (ver placeCamera()).
    void initialize();

    // Avanza el ciclo del sol y las animaciones y aplica la entrada a la
    // camara.
    void update(const dm::Input& input, float delta_seconds);

    const LightSet& lights() const { return lights_; }
    // Editable (editor): las luces puntuales y los focos se usan tal cual;
    // el sol lo recalcula update() a partir de la hora (setTimeOfDayHours).
    LightSet& lights() { return lights_; }
    // El sol y el ambiente tal como los dejo el ultimo updateSun() (update()
    // o setCelestial), sin el color ni la intensidad que les pone el editor
    // en lights(): cada sincronizacion parte de aqui (con dos vistas se
    // sincroniza dos veces por frame sin un update() entre medias).
    const DirectionalLight& physicalSun() const { return physical_sun_; }
    const AmbientLight& physicalAmbient() const { return physical_ambient_; }

    // Carga un modelo con assimp y devuelve su indice. Lanza si falla.
    // `force_static`: escenario, ver asset::loadModel.
    std::uint32_t loadModel(const std::filesystem::path& path, bool force_static = false);
    // Un modelo ya cargado (p. ej. de un .crdata de CramionCore). Devuelve su
    // indice. La direccion del ModelData no cambia mientras siga en la escena
    // (los Animator guardan un puntero a el).
    std::uint32_t addModel(asset::ModelData model);
    // Quita los ultimos modelos a partir de `count` (y nada mas: los actores
    // que los usen deben quitarse antes).
    void truncateModels(std::size_t count);
    // Si es false, update() no avanza la animacion de los actores (la lleva
    // quien los gestione, p. ej. el componente Animator de CramionCore).
    void setAnimateActors(bool animate) { animate_actors_ = animate; }

    // Coloca una instancia del modelo de pie sobre el terreno, cerca de (x, z)
    // y mirando en la direccion `yaw` (radianes, 0 = +Z). Se escala para que
    // mida `height` unidades y reproduce en bucle su primera animacion.
    void spawnActor(std::uint32_t model, float x, float z, float height, float yaw);

    // Coloca un modelo tal cual viene (escenarios: San Miguel, Sponza...),
    // con la transformacion indicada y sin escalarlo.
    void spawnStatic(std::uint32_t model,
                     const core::Mat4& transform = core::Mat4::identity());

    // Ajusta a mano los materiales llamados `name` de un modelo cargado. Los
    // OBJ no guardan PBR y a veces el exportador pierde propiedades (el suelo
    // de marmol pulido de Sibenik llega como "mate"). Hay que llamarlo antes
    // de subir los modelos al renderizador. Devuelve cuantos cambio.
    // `reflectance` es el F0 de la parte no metalica (0.04 por defecto).
    // `albedo_scale` multiplica el color base (lineal): el vidrio opaco de
    // una ventana casi no tiene difuso (la luz se pierde en el interior).
    // `base_color` (lineal), si tiene alguna componente >= 0, sustituye al
    // color base antes de escalarlo: los MTL de Phong dejan los metales con
    // Kd casi negro (su color va en Ks) y en PBR el color de un metal ES su
    // reflejo.
    std::uint32_t overrideMaterial(std::uint32_t model, const std::string& name, float roughness,
                                   float metallic = 0.0f, float reflectance = 0.04f,
                                   float albedo_scale = 1.0f,
                                   const core::Vec3& base_color = core::Vec3{-1.0f, -1.0f, -1.0f});

    // Marca los normal maps de un modelo como de convenio DirectX (+Y hacia
    // abajo). Para los assets de Unreal o Lumberyard (Bistro), cuyo archivo
    // no lo indica. Antes de subir los modelos.
    void setDirectXNormalMaps(std::uint32_t model, bool directx);

    // Situa la camara en `position` mirando hacia `target`.
    void placeCamera(const core::Vec3& position, const core::Vec3& target);

    const std::vector<std::unique_ptr<asset::ModelData>>& models() const { return models_; }
    // Cambia los datos de un modelo ya anadido (mismo indice: los actores que
    // lo usan siguen valiendo). Hay que volver a subir los modelos.
    void replaceModel(std::uint32_t index, asset::ModelData model);
    // Los materiales de un modelo, para cambiar sus factores en vivo (o
    // anadirle clips). Para cambiar un modelo, siempre por aqui o por
    // replaceModel: avisan antes a los hilos que lo estan leyendo.
    asset::ModelData* modelData(std::uint32_t index) {
        beforeModelWrite(index, index + 1);
        return index < models_.size() ? models_[index].get() : nullptr;
    }
    // Lo llama la escena antes de cambiar o quitar los modelos [first, last):
    // el renderizador espera ahi a sus hilos de subida que los esten leyendo.
    void setModelWriteHook(std::function<void(std::uint32_t first, std::uint32_t last)> hook) const {
        model_write_hook_ = std::move(hook);
    }
    // "Solo base de variantes": el modelo esta en la escena porque sus
    // variantes de material (.crmat) parten de el, pero ninguna instancia lo
    // dibuja tal cual. El renderizador no lo sube hasta que alguna lo dibuje
    // y el streaming lo saca en cuanto deja de dibujarse (sus texturas, que
    // todas las variantes sustituyen, eran VRAM para nada).
    void setVariantBaseOnly(std::uint32_t model, bool base_only) {
        if (model >= models_.size()) return;
        if (variant_base_only_.size() < models_.size()) variant_base_only_.resize(models_.size(), 0);
        variant_base_only_[model] = base_only ? 1 : 0;
    }
    bool variantBaseOnly(std::uint32_t model) const {
        return model < variant_base_only_.size() && variant_base_only_[model] != 0;
    }

    const std::vector<Actor>& actors() const { return actors_; }
    // Editable (editor): el renderizador lee el transform de cada actor en
    // cada frame. (La estructura de los rayos y el mapa de lluvia se
    // construyen al subir la escena: un objeto movido no los actualiza.)
    std::vector<Actor>& actors() { return actors_; }
    void removeActor(std::size_t index);
    // Quita todos los modelos y actores (las luces locales y la camara se
    // quedan). Despues hay que volver a llamar a uploadModels().
    void clear();

    Camera& camera() { return camera_; }
    const Camera& camera() const { return camera_; }

    // Estado de los interruptores de la demo (para mostrarlo en el titulo).
    bool dayCycleEnabled() const { return day_cycle_enabled_; }

    // Sol fijo en una direccion (hacia el sol): el del cielo fotografiado de
    // un mapa de entorno HDR. Mientras este fijado no hay ciclo de dia ni
    // salto a la noche (la foto es de una hora concreta). nullopt lo suelta.
    void setFixedSun(const std::optional<core::Vec3>& to_sun) { fixed_sun_ = to_sun; }
    bool sunFixed() const { return fixed_sun_.has_value(); }

    // Hora del dia en [0, 24): 6 = amanecer, 12 = mediodia, 18 = ocaso.
    float timeOfDayHours() const;
    // Hora del dia (0-24) y ciclo automatico, para controlarlos desde fuera.
    void setTimeOfDayHours(float hours);
    void setDayCycleEnabled(bool enabled) { day_cycle_enabled_ = enabled; }

    // Sol y luna dados desde fuera (sistema de ambiente: su recorrido real
    // con la latitud y la fecha). Sustituye al arco de la hora mientras este
    // puesto (no al sol fijo de un cielo HDR). Recalcula las luces ya.
    // nullopt lo suelta.
    struct Celestial {
        core::Vec3 to_sun;
        core::Vec3 to_moon;
    };
    void setCelestial(const std::optional<Celestial>& celestial) {
        celestial_ = celestial;
        updateSun(0.0f);
    }
    bool celestialSet() const { return celestial_.has_value(); }

private:
    void createLights();
    void updateSun(float delta_seconds);

    Camera camera_;
    LightSet lights_;
    // Copia del sol y del ambiente de lights_ al terminar updateSun().
    DirectionalLight physical_sun_;
    AmbientLight physical_ambient_;

    // unique_ptr: los Animator guardan un puntero a su modelo, que no debe
    // moverse al crecer el vector.
    std::vector<std::unique_ptr<asset::ModelData>> models_;
    mutable std::function<void(std::uint32_t, std::uint32_t)> model_write_hook_;
    void beforeModelWrite(std::uint32_t first = 0, std::uint32_t last = UINT32_MAX) const {
        if (model_write_hook_) model_write_hook_(first, last);
    }
    std::vector<Actor> actors_;
    std::vector<std::uint8_t> variant_base_only_;  // por modelo (setVariantBaseOnly)

    float time_seconds_ = 0.0f;
    // Angulo del sol en su arco: 0 = amanecer, pi/2 = mediodia, pi = ocaso,
    // de pi a 2*pi es de noche.
    float sun_angle_ = core::radians(55.0f);

    bool day_cycle_enabled_ = false;
    bool animate_actors_ = true;
    std::optional<core::Vec3> fixed_sun_;
    std::optional<Celestial> celestial_;
};

}  // namespace cramion::scene

#endif  // CRAMION_SCENE_SCENE_H
