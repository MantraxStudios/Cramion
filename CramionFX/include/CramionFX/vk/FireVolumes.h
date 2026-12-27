#ifndef CRAMION_VK_FIRE_VOLUMES_H
#define CRAMION_VK_FIRE_VOLUMES_H

#include "CramionFX/core/Math.h"
#include "CramionFX/scene/Light.h"
#include "CramionFX/vk/GpuMemoryStats.h"
#include "CramionFX/vk/VulkanBuffer.h"
#include "CramionFX/vk/VulkanCommon.h"
#include "CramionFX/vk/VulkanImage.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace cramion::gfx {

class CloudNoise;
class FirePass;
class VulkanDevice;
struct FireZone;

// Algo que se cruza con un fuego: el aire lo rodea y, si se mueve, lo empuja.
struct FireShape {
    enum class Type : int { Sphere = 0, Box = 1, Capsule = 2, Plane = 3 };
    Type type = Type::Box;
    core::Vec3 a{};         // centro, punto 0 o normal (m, escena)
    core::Vec3 b{};         // medias medidas, punto 1 o (distancia, 0, 0)
    core::Quat rotation{};  // de la caja
    float radius = 0.0f;
    core::Vec3 velocity{};  // m/s
};

// Los ajustes de fabrica (FireVolumes::preset).
enum class FirePreset : int { Campfire = 0, Torch, Fireplace, ChimneySmoke, BlackSmoke, Car, Explosion, Count };

// Un fuego o un humo en este cuadro (componente FireVolume, o el de un incendio).
struct FireVolumeDesc {
    enum class Source : int { Disc = 0, Sphere = 1, Box = 2 };

    std::uint64_t id = 0;                    // el mismo mientras viva (0 = no se dibuja)
    core::Vec3 position{};                   // centro de la fuente (m, escena)
    core::Vec3 size{2.4f, 4.0f, 2.4f};       // la caja donde cabe: ancho, alto, fondo (m)
    core::Vec3 offset{};                     // cuanto se aparta la caja de la fuente (m; el viento)
    bool floor = true;                       // hay suelo a la altura `floor_height`
    float floor_height = 0.0f;               // m, escena

    // --- La fuente ---
    Source source = Source::Disc;
    core::Vec3 source_size{0.35f, 0.08f, 0.35f};  // radios o medias medidas (m)
    float yaw = 0.0f;                        // giro de la fuente alrededor de la vertical (rad)
    float flame = 1.0f;                      // cuanto arde ahora (0 apagado .. 1)
    float smoke_source = 0.0f;               // humo que echa sin llama (chimenea), por s
    float smoke_heat = 0.0f;                 // y lo caliente que sale (0..1)
    float exit_speed = 0.6f;                 // m/s hacia arriba al salir
    float blast = 0.0f;                      // explosion: cuanto se expande ahora la fuente (1/s)

    // --- La llama ---
    float flame_height = 1.2f;               // m, sin viento
    float flame_intensity = 1.0f;
    float flame_opacity = 0.0f;              // 1/m (0 = segun el tamano)
    float flame_temperature = 1950.0f;       // K del nucleo
    core::Vec3 flame_tint{1.0f, 1.0f, 1.0f};
    float flame_life = 0.0f;                 // s (0 = segun la altura)
    float expansion = 1.5f;                  // cuanto se hincha al arder (1/s)

    // --- El humo ---
    float soot = 0.5f;                       // humo que deja la llama
    float smoke_density = 1.0f;              // lo que tapa
    core::Vec3 smoke_color{0.55f, 0.55f, 0.56f};  // lineal
    float smoke_life = 4.0f;                 // s hasta deshacerse
    float ember = 0.3f;                      // el humo recien salido, al rojo (0..1)

    // --- El aire ---
    float buoyancy = 1.0f;                   // lo que sube lo caliente (1 = de verdad)
    float cooling = 1.0f;
    float turbulence = 1.0f;
    float swirl = 1.0f;                      // remolinos
    float detail = 0.6f;                     // bultos del humo mas finos que la rejilla (0..1)
    core::Vec3 wind{};                       // m/s

    float presence = 1.0f;                   // 0..1: aparece y desaparece sin salto
    float delta = 1.0f / 60.0f;              // s de juego desde el cuadro anterior (0 = en pausa)
    float seed = 0.0f;                       // 0..1
    float quality = 1.0f;                    // detalle de la rejilla (0,5 = la mitad de celdas por lado)
    bool casts_shadow = true;                // el humo da sombra
    std::vector<FireShape> shapes;           // lo que tiene cerca

    // Un incendio (componente Fire): arde lo que dice su mapa (FirePass). Lo pone setZones().
    int zone = -1;                           // capa del mapa (-1 = no es un incendio)
    core::Vec4 zone_rect{};                  // esquina (x, z), lado (m) y parte del mapa usada
    float zone_base = 0.0f;                  // altura desde la que cuenta su suelo (m)
    // La alfombra de llamas de los incendios: la caja se repite en x y z.
    bool tiled = false;
};

// Lo que lee cada shader de un volumen. Debe coincidir con FireVolumeGpu
// (fire_volume.glsl, std430).
struct GpuFireVolume {
    core::Vec4 box_min{};
    core::Vec4 box_size{};
    std::int32_t grid[4] = {};
    core::Vec4 source{};
    core::Vec4 source_size{};
    core::Vec4 emit{};
    core::Vec4 motion{};
    core::Vec4 decay{};
    core::Vec4 burn{};
    core::Vec4 tongues{};
    core::Vec4 flow{};
    core::Vec4 flame{};
    core::Vec4 heat{};
    core::Vec4 smoke{};
    core::Vec4 wind{};
    core::Vec4 detail{};
    core::Vec4 fade{};
    std::int32_t extra[4] = {};
    core::Vec4 zone{};
    core::Vec4 shape{};
};
static_assert(sizeof(GpuFireVolume) == 20 * 16, "GpuFireVolume debe coincidir con fire_volume.glsl");

struct GpuFireShape {
    core::Vec4 a{};
    core::Vec4 b{};
    core::Vec4 rotation{};
    core::Vec4 velocity{};
};

inline constexpr std::uint32_t kFireLights = 8;

struct GpuFireFrame {
    core::Vec4 to_sun{};
    core::Vec4 sun{};
    core::Vec4 cloud_shadow{};
    core::Vec4 ground{};
    core::Vec4 sizes{};
    core::Vec4 pattern{};
    core::Vec4 options{};
    std::int32_t counts[4] = {};
    core::Vec4 light_position[kFireLights]{};
    core::Vec4 light_color[kFireLights]{};
};

// Fuego y humo volumetricos simulados en la GPU.
//
// Cada volumen es una caja con el aire de dentro: velocidad (rejilla de caras),
// temperatura, humo y vida de la llama (al doble de resolucion). En cada paso el
// aire se lleva a si mismo, lo caliente sube, el viento empuja, los remolinos
// aguantan y la presion (multimalla) hace que rodee lo que se cruza; la llama vive
// su tiempo, calienta el aire y deja hollin. Todos los volumenes van a la vez, asi
// que las barreras no crecen con ellos.
//
// Se dibujan como las nubes (VolumetricClouds): rayos a media resolucion, uno de
// cada cuatro texeles si ocupan mucha pantalla, y los cuadros anteriores llevados a
// donde esta ahora la llama. La luz de dentro va en su propia rejilla: el sol con el
// humo que lo tapa y las sombras de la escena, el cielo por cada lado, el resplandor
// de la llama y las lamparas cercanas.
//
// Sin fuego en la escena no hay nada reservado ni se graba nada. En el modo
// compatible (moviles) no se crea: alli sigue el dibujo de FirePass.
class FireVolumes {
public:
    static constexpr std::uint32_t kMaxVolumes = 48;    // los que se dibujan
    static constexpr std::uint32_t kMaxGrids = 16;      // los que se simulan
    static constexpr std::uint32_t kMaxShapes = 24;     // obstaculos por volumen
    static constexpr std::uint32_t kLevels = 4;         // de la presion
    static constexpr vk::Format kFormat = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::ImageLayout kLayout = vk::ImageLayout::eGeneral;

    struct Light {
        core::Vec3 position{};
        float range = 0.0f;
        core::Vec3 color{};  // lineal, por intensidad
    };

    // Lo que no es de la clase y leen sus shaders.
    struct Inputs {
        vk::Buffer camera{};
        vk::DeviceSize camera_size = 0;
        vk::Buffer shadows{};
        vk::DeviceSize shadows_size = 0;
        vk::Buffer irradiance{};
        vk::ImageView depth{};
        vk::ImageView normal{};          // G-buffer: para su reflejo en lo pulido
        vk::ImageView albedo{};
        vk::ImageView material{};
        vk::ImageView shadow_map{};
        vk::Sampler shadow_sampler{};
        vk::ImageLayout shadow_layout{};
        vk::ImageView cloud_shadow{};
        vk::Image cloud_shadow_image{};  // para la barrera de la capa del humo
        bool smoke_layer = false;        // tiene esa capa (VolumetricClouds::kSmokeShadowLayer)
        vk::ImageView noise{};
        vk::Sampler noise_sampler{};
        vk::ImageView blue_noise{};
        vk::ImageView zone_map{};        // los incendios (FirePass)
        vk::ImageView zone_height{};
        vk::Sampler zone_sampler{};
    };

    // Lo de la vista que se va a grabar.
    struct View {
        core::Vec3 to_sun{0.0f, 1.0f, 0.0f};
        core::Vec3 sun_radiance{};
        core::Vec4 cloud_shadow{};
        core::Vec3 ground_light{0.1f, 0.1f, 0.1f};  // lo que devuelve el suelo
        float sky = 1.0f;
        float exposure = 1.0f;        // la que se esta viendo (de ella sale el color de la llama)
        core::Vec3 camera{};
        core::Mat4 view_projection = core::Mat4::identity();  // sin jitter
        float projection_y = 1.7f;    // projection[1][1]
        float delta = 0.0f;           // s reales desde el cuadro anterior
        int quality = 2;              // 0 baja .. 3 ultra
        vk::Extent2D extent{};        // de la imagen a media resolucion
        bool active = true;           // esta vista dibuja fuego
        bool isolated = false;        // sin historia ni simulacion (sonda, Render Texture)
        bool second_eye = false;
        bool mirrors = false;         // se refleja en lo pulido y lo mojado
        std::vector<Light> lights;
    };

    struct Stats {
        std::uint32_t volumes = 0;    // los que se piden
        std::uint32_t drawn = 0;      // los que se ven
        std::uint32_t simulated = 0;  // rejillas en marcha
        std::uint64_t cells = 0;      // celdas finas en total
        std::uint64_t memory_bytes = 0;
        std::uint32_t steps = 0;      // del ultimo cuadro
    };

    void create(const VulkanDevice& device, std::uint32_t frames_in_flight, vk::Format color_format,
                const vk::raii::DescriptorSetLayout& fog_layout);
    void destroy();
    bool ready() const { return device_ != nullptr; }

    // Los de este cuadro (antes de update()).
    void setVolumes(std::vector<FireVolumeDesc> volumes);
    // Los incendios (los mismos que FirePass::setZones, que sube sus mapas).
    void setZones(const std::vector<FireZone>& zones);
    // Junta unos y otros (antes de reaches() y de update()). `delta` = s desde el cuadro anterior.
    void gather(float delta);
    bool empty() const { return volumes_.empty() && grids_.empty(); }

    // Reparte las rejillas, decide los pasos y rellena los buffers del cuadro.
    // Devuelve a cuanto esta lo mas cercano (m), o un numero negativo si no se ve nada.
    float update(std::uint32_t frame, const View& view, const Inputs& inputs);

    // Un paso (o dos) de todos los volumenes. Una vez por cuadro.
    void recordSimulation(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    // La luz de dentro (con las sombras de la escena ya dibujadas).
    void recordLight(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    // Los rayos y el resultado (con la profundidad como textura).
    void recordTrace(const vk::raii::CommandBuffer& cmd, std::uint32_t frame);
    // Sobre la escena: dentro de una pasada con la imagen HDR como destino.
    void recordComposite(const vk::raii::CommandBuffer& cmd, std::uint32_t frame, vk::DescriptorSet fog_set,
                         vk::Extent2D extent) const;

    // Hay algo dibujado en esta vista (tras update()).
    bool visible() const { return visible_; }
    // A cuanto de la camara acaba el ultimo (km).
    float reach() const { return reach_; }
    // Lo mas clara que sale una llama (fireFilm), en radiancia de la escena.
    float filmTop() const { return data_.options.w; }
    // Hay algo que simular en este cuadro (tras update()).
    bool simulating() const { return simulate_; }
    // El resultado que leen los demas (dos capas como las de las nubes). Siempre vale.
    vk::ImageView result() const;
    vk::Sampler sampler() const { return *linear_sampler_; }

    void invalidateHistory() { history_valid_ = false; }
    // El origen del mundo se ha movido: las cajas van con el.
    void shiftOrigin(const core::Vec3& offset);

    const Stats& stats() const { return stats_; }
    // Hay humo que da sombra: esta en la capa kSmokeShadowLayer del mapa de las nubes.
    bool shadows() const { return shadow_count_ > 0; }
    void resetSimulation();

    // Lo que hay ahora en la rejilla de un fuego (pruebas y medidas): espera a la GPU
    // y lo copia. Falso si ese fuego no tiene rejilla.
    struct Snapshot {
        std::array<std::int32_t, 3> cells{};  // de velocidad (lo que se ve, el doble por lado)
        core::Vec3 box_min{};
        float cell = 0.0f;                    // m
        std::vector<core::Vec4> velocity;     // xyz en la cara de menos de cada celda, w = hueco libre
        std::vector<core::Vec4> scalars;      // temperatura, humo, vida de la llama y edad
        std::vector<core::Vec4> light;        // luz de todas partes y camino optico hasta el sol
    };
    bool snapshot(std::uint64_t id, Snapshot& out) const;

    // Hoguera, antorcha, chimenea... con su caja, su fuente y su humo (sin `id`,
    // `position` ni `floor_height`, que son de cada sitio).
    static FireVolumeDesc preset(FirePreset preset);

    // Ensancha la caja hacia donde el viento se lleva el humo (`size` y `offset`).
    static void fitWind(FireVolumeDesc& desc);

    // La luz que da ahora la llama de un fuego (la que se vio hace unos cuadros), para
    // poner ahi la que alumbra la escena. Falso si aun no se sabe.
    struct Emission {
        core::Vec3 position{};  // m, escena
        core::Vec3 color{};     // lineal: intensidad de una luz puntual (la luz por m2 que cuadra con la llama)
        float radius = 0.0f;    // m, lo que ocupa
    };
    bool emission(std::uint64_t id, Emission& out) const;
    // La luz puntual con la que alumbra la escena: sale de la llama que se ve (`seen`) o, si
    // aun no se sabe (nullptr), de lo que suele dar una asi. `state` va de un cuadro al
    // siguiente. Falso si no da luz.
    struct Lamp {
        core::Vec3 position{};
        float power = 0.0f;
        bool placed = false;
    };
    static bool lamp(const Emission* seen, const FireVolumeDesc& desc, float clock, float delta, Lamp& state, scene::PointLight& out);
    // ¿Llega esa lampara a algun volumen?
    bool reaches(const core::Vec3& position, float range) const;
    // Que parte de esa lampara es luz de verdad: las de las llamas (`lamp`) van aumentadas.
    float lampShare(const core::Vec3& position) const;

    // De lo que se pide a lo que usa el solver (para las pruebas).
    static GpuFireVolume tune(const FireVolumeDesc& desc, const std::array<std::int32_t, 3>& cells, float cell,
                              const core::Vec3& box_min);
    // Celdas de velocidad por lado para esa caja: multiplos de 8, casi cubicas.
    static std::array<std::int32_t, 3> gridFor(const core::Vec3& size, float across, std::int64_t max_cells);
    // Las de varios a la vez, sin que ninguno pase de `each` ni entre todos de `total`: si no
    // caben, todas algo menos finas (nadie se queda sin la suya).
    struct GridWish {
        core::Vec3 size{};
        float across = 16.0f;  // celdas a lo ancho
    };
    static std::vector<std::array<std::int32_t, 3>> shareGrids(const std::vector<GridWish>& wishes, std::int64_t each, std::int64_t total);

private:
    struct Texture3D {
        vk::raii::Image image{nullptr};
        vk::raii::ImageView view{nullptr};
        std::vector<vk::raii::ImageView> mips;
        vk::DeviceSize offset = 0;
        vk::Extent3D extent{};
    };
    // Una simulacion: sus texturas, su memoria y sus sets (cual se lee y cual se escribe).
    struct Grid {
        std::array<std::int32_t, 3> cells{};
        GpuMemoryTicket ticket;
        vk::raii::DeviceMemory memory{nullptr};
        std::array<Texture3D, 2> velocity;
        std::array<Texture3D, 2> scalars;
        Texture3D center;
        Texture3D curl;
        Texture3D glow;
        Texture3D bricks;
        Texture3D light;
        VulkanBuffer solver;
        vk::raii::DescriptorPool pool{nullptr};
        std::vector<vk::raii::DescriptorSet> sets;

        std::uint64_t owner = 0;     // de quien es (0 = libre)
        std::uint32_t parity = 0;    // que textura se lee
        bool fresh = true;           // aun no se ha usado: hay que limpiarla
        bool filled = false;         // ya hay un paso anterior que leer
        core::Vec3 box_min{};
        core::Vec3 size{};           // la caja que se pidio al hacerla
        float cell = 0.0f;
        double clock = 0.0;          // s de este fuego
        Emission light_now;          // la luz de su llama
        bool light_known = false;
        float pending = 0.0f;        // s que faltan por simular
        float idle = 0.0f;           // s sin dueno o sin nada que arda
        // Lo decidido para este cuadro.
        std::uint32_t steps = 0;
        float step_seconds = 0.0f;
        core::Vec3 shift{};
        std::uint32_t slot = 0;      // su GpuFireVolume
        bool lit = false;            // hay que rehacer su luz
        bool seen = true;            // sale en la imagen (si no, solo hace falta la luz que da)
        bool tiled = false;          // la alfombra de llamas
        bool zone = false;           // un incendio
        std::uint32_t lights = 0;    // las veces que se ha hecho (tras la primera, media rejilla cada vez)
        std::shared_ptr<Grid> from;  // otra resolucion de la que copiar lo que habia
    };
    // Un volumen que se dibuja.
    struct Draw {
        std::uint32_t slot = 0;
        std::size_t grid = 0;
        float distance = 0.0f;
        vk::Rect2D rect{};  // en texeles del resultado
    };
    struct Push {
        std::int32_t info[4] = {};
        core::Vec4 step{};
        core::Vec4 shift{};
        std::int32_t rect[4] = {};
    };

    std::shared_ptr<Grid> makeGrid(const std::array<std::int32_t, 3>& cells);
    Texture3D makeTexture(vk::Extent3D extent, vk::Format format, std::uint32_t mips) const;
    void assignGrids(const View& view);
    void resize(vk::Extent2D extent);
    void writeFrameSet(std::uint32_t frame, const Inputs& inputs);
    vk::Rect2D screenRect(const core::Vec3& low, const core::Vec3& high, const View& view) const;
    void dispatch(const vk::raii::CommandBuffer& cmd, const Grid& grid, const Push& push,
                  std::array<std::uint32_t, 3> groups) const;
    void barrier(const vk::raii::CommandBuffer& cmd) const;
    void bindPass(const vk::raii::CommandBuffer& cmd, const vk::raii::Pipeline& pipeline) const;

    const VulkanDevice* device_ = nullptr;
    std::uint32_t frames_ = 0;
    std::uint32_t frame_ = 0;

    vk::raii::Sampler linear_sampler_{nullptr};
    vk::raii::Sampler repeat_sampler_{nullptr};
    vk::raii::Sampler point_sampler_{nullptr};
    vk::raii::DescriptorSetLayout grid_layout_{nullptr};
    vk::raii::DescriptorSetLayout frame_layout_{nullptr};
    vk::raii::DescriptorSetLayout composite_layout_{nullptr};
    vk::raii::PipelineLayout pipeline_layout_{nullptr};
    vk::raii::PipelineLayout composite_pipeline_layout_{nullptr};
    vk::raii::DescriptorPool pool_{nullptr};
    std::vector<vk::raii::DescriptorSet> frame_sets_;
    std::vector<vk::raii::DescriptorSet> composite_sets_;

    vk::raii::Pipeline velocity_{nullptr};
    vk::raii::Pipeline divergence_{nullptr};
    vk::raii::Pipeline pressure_{nullptr};
    vk::raii::Pipeline coarse_{nullptr};
    vk::raii::Pipeline project_{nullptr};
    vk::raii::Pipeline center_{nullptr};
    vk::raii::Pipeline scalars_{nullptr};
    vk::raii::Pipeline glow_{nullptr};
    vk::raii::Pipeline bricks_{nullptr};
    vk::raii::Pipeline light_{nullptr};
    vk::raii::Pipeline emission_{nullptr};
    vk::raii::Pipeline shadow_{nullptr};
    vk::raii::Pipeline trace_{nullptr};
    vk::raii::PipelineLayout zone_layout_{nullptr};  // el de siempre y, en el set 2, la rejilla de la alfombra
    vk::raii::Pipeline zone_trace_{nullptr};
    vk::raii::Pipeline resolve_{nullptr};
    vk::raii::Pipeline soften_{nullptr};
    vk::raii::Pipeline composite_{nullptr};
    vk::raii::Pipeline reflect_{nullptr};

    std::vector<VulkanBuffer> frame_buffers_;
    std::vector<VulkanBuffer> volume_buffers_;
    std::vector<VulkanBuffer> shape_buffers_;
    std::vector<VulkanBuffer> emission_buffers_;  // lo que escribe fire_emission.comp, uno por cuadro en vuelo
    // De quien es cada hueco de emission_buffers_ (0 = nadie) y donde estaba su caja.
    std::vector<std::vector<std::pair<std::uint64_t, core::Vec3>>> emission_owners_;

    VulkanImage empty_;                    // lo que se lee sin fuego
    VulkanImage traced_;
    VulkanImage result_;                   // lo que se pone sobre la escena
    VulkanImage history_;                  // el de la vista principal, copiado
    VulkanImage soft_;                     // y cuatro veces menor, para seguir los reflejos
    vk::Rect2D dirty_{};                   // donde hay algo pintado en result_
    vk::Extent2D extent_{};
    bool images_fresh_ = false;            // recien creadas: hay que limpiarlas

    std::vector<FireVolumeDesc> volumes_;
    std::vector<std::shared_ptr<Grid>> grids_;
    std::vector<GpuFireVolume> gpu_;
    std::vector<GpuFireShape> gpu_shapes_;
    std::vector<Draw> draws_;
    std::vector<std::size_t> assigned_;    // volumen -> rejilla (o npos)
    GpuFireFrame data_{};
    vk::Rect2D trace_rect_{};              // en texeles del resultado
    float reach_ = 0.0f;                   // a cuanto acaba el fuego mas lejano (km)
    bool mirrors_ = false;                 // View::mirrors
    std::uint32_t rays_ = 1;               // texeles por rayo: 1, 2 (a tresbolillo) o 4
    std::uint32_t frame_index_ = 0;
    double clock_ = 0.0;
    float quiet_ = 0.0f;                   // s sin fuegos: al rato se suelta todo
    bool visible_ = false;
    bool history_valid_ = false;
    bool isolated_ = false;
    bool simulate_ = false;
    Stats stats_{};
    // La sombra del humo: una casilla por volumen, los que mas se notan primero.
    struct ShadowTile {
        std::uint32_t slot = 0;
        std::size_t grid = 0;
    };
    // Los incendios: que trozo de su mapa arde.
    struct Zone {
        const void* cells = nullptr;   // el mapa mirado
        std::uint64_t id = 0;
        core::Vec3 origin{};
        float size = 0.0f;
        bool active = false;
        bool flames = false;
        core::Vec2 found_low{}, found_high{};  // lo que arde o echa humo (m, desde la esquina)
        core::Vec2 low{}, high{};              // la caja que se usa (con margen, para no rehacerla siempre)
        FireVolumeDesc desc;
    };
    std::array<Zone, 4> zones_{};
    std::uint64_t zone_ids_ = 0;
    std::vector<FireVolumeDesc> local_;  // los de setVolumes()
    std::size_t carpet_ = static_cast<std::size_t>(-1);  // la rejilla de la alfombra (con -1, no hay)
    std::vector<std::size_t> order_;  // volumes_, los que mas se notan primero
    std::vector<ShadowTile> shadow_tiles_;
    std::uint32_t shadow_count_ = 0;
    vk::Image shadow_image_{};
};

}  // namespace cramion::gfx

#endif  // CRAMION_VK_FIRE_VOLUMES_H
