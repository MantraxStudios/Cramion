#ifndef CRAMION_CORE_WATER_H
#define CRAMION_CORE_WATER_H

// Agua procedural (sin texturas), para oceano/playa, lagos y rios:
//
//   WaterBody     el componente. Oceano: plano infinito a la altura de la
//                 entidad con oleaje FFT (espectro JONSWAP en 4 cascadas,
//                 como Crest). Lago: rectangulo (size) con olas suaves
//                 (Gerstner); la orilla la pone el terreno. Rio: cinta que
//                 sigue sus puntos (locales a la entidad), con corriente.
//   sampleWater   altura, normal y velocidad del agua en un punto: la misma
//                 superficie que dibuja la GPU (las mismas amplitudes del
//                 espectro, transformada inversa en la CPU), para la
//                 flotacion de Jolt y para consultas del juego.
//   oceanSpectrum el espectro del oceano (lo sube RenderSync a la GPU).
//   waterTime     reloj compartido por el render y la fisica.
//
// Las olas notan el fondo (WaterGround.h): se achican con la hondura, y en la
// playa del oceano se forman las de orilla (WaterShore.h), que crecen, rompen
// y suben por la arena.

#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/water/WaterShore.h"

#include <CramionFX/core/Math.h>

#include <cstdint>
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace cramion::water {

enum class WaterType : int { Ocean = 0, Lake = 1, River = 2 };

struct RiverPoint {
    core::Vec3 position{};  // local a la entidad
    float width = 8.0f;     // metros
};

struct WaterBody {
    WaterType type = WaterType::Lake;
    core::Vec2 size{80.0f, 80.0f};  // lago: ancho x largo (m)

    // --- Oleaje (Gerstner, 8 ondas alrededor del viento) ---
    float wave_height = 0.25f;     // altura de la ola principal (m)
    float wavelength = 10.0f;      // de la ola principal (m)
    float wave_speed = 1.0f;       // 1 = velocidad fisica en aguas profundas
    float steepness = 0.45f;       // 0 = senoidal, 1 = crestas afiladas
    float wind_direction = 30.0f;  // grados (0 = +X)
    float wind_spread = 35.0f;     // grados de dispersion de las ondas
    float flow_speed = 1.5f;       // rio: corriente (m/s)
    // Oceano (FFT): viento y mar de fondo. wind_speed > 0 calcula la altura
    // y la longitud de onda del espectro JONSWAP con el viento y el fetch
    // (distancia sobre la que sopla); 0 = wave_height / wavelength a mano.
    float wind_speed = 0.0f;       // m/s
    float fetch = 300.0f;          // km
    float swell_height = 0.0f;     // mar de fondo (m, altura significativa)
    float swell_wavelength = 120.0f;
    float swell_direction = 0.0f;  // grados (0 = +X)

    // --- Aspecto ---
    // El color, de lo que lleva el agua (WaterOptics.h) en vez de los tres de
    // abajo. Las escenas de antes no lo traen: siguen con sus colores.
    bool natural_color = false;
    float tannin = 2.6f;           // 1/m a 440 nm: lo que sueltan las hojas (ambar)
    float sediment = 2.5f;         // g/m3 en suspension (barro)
    float algae = 1.0f;            // mg/m3 de clorofila (verde)
    core::Vec3 shallow_color{0.10f, 0.42f, 0.38f};  // dispersion (lo que tine el agua)
    core::Vec3 deep_color{0.012f, 0.055f, 0.075f};   // color del agua profunda
    float clarity = 4.0f;          // metros hasta que el fondo casi no se ve
    float roughness = 0.05f;
    float refraction = 0.5f;
    float detail = 1.0f;           // ondulacion fina (viento)
    float foam = 1.0f;             // espuma de crestas y orilla
    float shore_foam = 1.5f;       // ancho de la espuma de orilla (m)
    float shore_waves = 1.0f;      // olas que rompen en la playa (tamano; 0 = ninguna)
    float shore_variety = 1.0f;    // en series y de tamanos distintos (0 = todas iguales)
    float shore_break = 1.0f;      // fuerza con que rompen (labio, espuma y salpicadura)
    float caustics = 1.0f;
    float scattering = 1.0f;       // luz a traves de las crestas
    float foam_persistence = 4.0f; // segundos que dura la espuma de las crestas (oceano)

    // --- Bajo el agua ---
    float god_rays = 1.0f;         // rayos de sol bajo la superficie
    float particles = 1.0f;        // particulas en suspension

    // --- Lo que lo toca ---
    float ripple_strength = 1.0f;  // ondas de lo que se mueve por el agua (1 = como en la vida real)
    float contact_foam = 1.0f;     // espuma alrededor de rocas, postes y cascos
    float wake_foam = 1.0f;        // estela: la espuma que deja detras lo que cruza el agua deprisa
    float wake_seconds = 20.0f;    // y lo que tarda en borrarse (s)
    bool dry_hulls = true;         // sin agua dentro de las barcas

    // --- Fisica (Jolt) ---
    bool buoyancy = true;
    float density = 1.0f;         // flotacion relativa (1 = agua)
    float drag = 0.5f;            // frenado de lo que flota
    // Capas de las entidades (EntityInfo::layer) que mueven el agua: sus
    // colliders, CharacterController, Rigidbody y agentes hacen ondas y estelas
    // al cruzarla, o son obstaculos contra los que rebotan. Por defecto, todas.
    std::uint32_t ripple_layers = 0xFFFFFFFFu;

    std::vector<RiverPoint> points;  // rio
    // Capas de render (RM2-capas): las camaras con alguna en su culling mask lo
    // dibujan. Por defecto la 0.
    std::uint32_t render_layers = 1u;

    void reflect(ecs::PropertyVisitor& v);
};

// Valores de fabrica de cada tipo (los menus del editor).
WaterBody oceanPreset();
WaterBody lakePreset();
WaterBody riverPreset();
// El mar de un mundo de bloques (VoxelWorld): oceano en calma a la escala de
// bloques de 1 m. Con el de oceano (olas de 1,1 m, rompientes y 7 m de
// claridad) el agua subia por encima de las playas, la espuma de la orilla
// dibujaba manchas blancas siguiendo los escalones del fondo y se veia todo
// el interior bajo el agua.
WaterBody voxelSeaPreset();

// Punto del agua bajo/sobre `position` (mundo).
struct WaterSample {
    bool inside = false;  // dentro de la extension del cuerpo
    float height = 0.0f;  // y de la superficie
    core::Vec3 normal{0.0f, 1.0f, 0.0f};
    core::Vec3 velocity{};  // corriente (rio) + movimiento orbital de la ola
};
WaterSample sampleWater(const WaterBody& body, const core::Mat4& world, const core::Vec3& position, float time);

// Desplazamiento Gerstner de un punto de la cuadricula (x, z del mundo) en el
// instante `time`: xyz = desplazamiento, `normal` y `jacobian` (espuma).
// `depth` = hondura (m): las olas largas se achican donde hay poca.
core::Vec3 gerstner(const WaterBody& body, float x, float z, float time, core::Vec3* normal = nullptr,
                    float* jacobian = nullptr, float depth = 1000.0f);

// Las olas que llegan a la playa de esa agua, segun su oleaje (height 0 = no hay).
ShoreSea shoreSea(const WaterBody& body);

// Linea central del rio en el mundo, subdividida (Catmull-Rom) cada `step` m:
// posicion y ancho por punto.
struct RiverSample {
    core::Vec3 position{};
    float width = 0.0f;
    core::Vec3 tangent{1.0f, 0.0f, 0.0f};
    float distance = 0.0f;  // a lo largo del rio (m)
};
std::vector<RiverSample> riverCenterline(const WaterBody& body, const core::Mat4& world, float step = 1.0f);
// Donde hace espuma un rio, por muestra de su linea: x = agua blanca (0..1): nace
// en los escalones, las cuestas fuertes y los estrechamientos y se deshace
// corriente abajo; y = curva (-1..1): > 0 si la orilla de fuera es la del lado
// (-tangente.z, tangente.x). El resto del rio va liso.
std::vector<core::Vec2> riverFoam(const std::vector<RiverSample>& line, float flow_speed);
// sampleWater con la linea central del rio ya calculada (riverCenterline con
// paso 1 m): para muchas consultas al mismo rio en el mismo instante (la
// flotacion de cada cuerpo en cada paso de la fisica).
WaterSample sampleWater(const WaterBody& body, const core::Mat4& world, const core::Vec3& position, float time,
                        const std::vector<RiverSample>& river_line);

// Firma de lo que da forma a un rio: sus puntos, sus anchos y la matriz. Si no
// cambia, su linea central (y su cinta) tampoco.
std::uint64_t riverHash(const WaterBody& body, const core::Mat4& world);

// Linea central de un rio (riverCenterline con paso 1 m) para guardarla en
// cache junto a su firma, con su caja en el plano xz ensanchada con el medio
// ancho: fuera de ella sampleWater no encuentra rio, asi que ni se busca.
struct RiverLine {
    std::uint64_t hash = 0;            // riverHash con la que se hizo
    std::vector<RiverSample> samples;  // paso 1 m
    core::Vec2 min{1e30f, 1e30f};      // caja xz (sin muestras: vacia)
    core::Vec2 max{-1e30f, -1e30f};
    // El punto (xz) cae en la caja, con `margin` metros de mas.
    bool mayContain(const core::Vec3& position, float margin = 0.0f) const {
        return position.x >= min.x - margin && position.x <= max.x + margin && position.z >= min.y - margin &&
               position.z <= max.y + margin;
    }
};
RiverLine riverLine(const WaterBody& body, const core::Mat4& world);
// sampleWater con la linea en cache: descarta por la caja antes de buscar la
// muestra mas cercana. Da lo mismo que las otras dos.
WaterSample sampleWater(const WaterBody& body, const core::Mat4& world, const core::Vec3& position, float time,
                        const RiverLine& river_line);

struct OceanSpectrum;
struct OceanCpuState;  // las olas del oceano en un instante (Water.cpp)

// Para muchas consultas a la misma agua en el mismo instante (las ondas, la
// flotacion): sampleWater busca en cada una el espectro, el estado del mar y el mapa
// de la orilla, con sus bloqueos; aqui se buscan una vez. `at` da lo mismo que
// sampleWater y vale desde varios hilos a la vez. El agua y la linea del rio tienen
// que seguir vivas mientras se use.
class WaterSampler {
public:
    WaterSampler(const WaterBody& body, const core::Mat4& world, float time, const RiverLine* river_line = nullptr);
    WaterSample at(const core::Vec3& position) const;

private:
    const WaterBody* body_ = nullptr;
    core::Mat4 world_ = core::Mat4::identity();
    float time_ = 0.0f;
    const RiverLine* river_line_ = nullptr;
    core::Vec3 origin_{};
    std::shared_ptr<const OceanSpectrum> spectrum_;
    std::shared_ptr<const OceanCpuState> state_;
    std::shared_ptr<const ShoreMap> shore_;  // nulo = sin olas de orilla
    ShoreSea shore_sea_{};
};

// --- Oceano FFT ---
// Cuatro cascadas de 128 x 128 modos (cada una 3.7 veces mas pequena que la
// anterior; cada onda del espectro esta en una sola cascada). La GPU hace la
// evolucion en el tiempo y la transformada inversa cada frame
// (water_fft.comp); la CPU, la misma suma de las tres cascadas grandes (todo
// su contenido cabe en 64 x 64) para la flotacion.
inline constexpr int kOceanCascades = 4;
inline constexpr int kOceanResolution = 128;
inline constexpr float kOceanPeriod = 256.0f;  // s: las frecuencias se redondean a multiplos de 2pi/periodo

struct OceanSpectrum {
    std::array<float, kOceanCascades> sizes{};           // lado de cada cascada (m)
    std::array<float, kOceanCascades> slope_variance{};  // pendiente^2 media de cada cascada (rugosidad lejana)
    float significant_height = 0.0f;  // altura significativa resultante (m)
    float peak_wavelength = 0.0f;     // m
    float choppiness = 0.0f;          // desplazamiento horizontal (crestas afiladas)
    float wave_speed = 1.0f;
    // Por cascada y modo (orden natural de la FFT: indice m -> k = m o m - N),
    // 8 floats: h0(k) (re, im), conj(h0(-k)) (re, im), omega, kx, kz, 0.
    std::vector<float> modes;
    std::uint64_t key = 0;  // firma de los parametros (cambia = otro espectro)
};
// Espectro de un oceano (en cache; se puede llamar desde cualquier hilo).
std::shared_ptr<const OceanSpectrum> oceanSpectrum(const WaterBody& body);
// Desplazamiento del oceano FFT en el punto de la cuadricula (x, z) relativo
// al origen del agua: xyz = desplazamiento; `normal` y `velocity` opcionales.
core::Vec3 oceanDisplacement(const WaterBody& body, float x, float z, float time, core::Vec3* normal = nullptr,
                             core::Vec3* velocity = nullptr);

float waterTime();
void advanceWaterTime(float delta_seconds);
// El reloj que dejara advanceWaterTime(delta_seconds).
float waterTimeAfter(float delta_seconds);
// Calcula en otro hilo las olas de `ocean` en el instante `time`, si alguien las leyo
// desde la ultima vez (son ~0,5 ms, y desde lejos nadie las mira). Nulo = no hace falta.
jobs::JobHandle prepareOcean(const WaterBody& ocean, float time);

// Quien sabe mejor si la camara esta bajo el agua (un mundo de bloques: una
// cueva bajo el nivel del mar no esta sumergida aunque el oceano sea un
// plano infinito). Devuelve 1 = bajo el agua, 0 = fuera, -1 = no sabe (se
// decide con el oleaje, como siempre). Vacio = sin nadie.
using UnderwaterOverride = std::function<int(const core::Vec3& camera)>;
void setUnderwaterOverride(UnderwaterOverride test);
int underwaterOverride(const core::Vec3& camera);

// El agua de un mundo de bloques (VoxelSystem), para sus ondas y su fondo.
struct BlockWater {
    // Altura de la superficie libre del agua mas cercana a `point`, a no mas de `radius` m
    // (0 = solo en su columna); false = no hay.
    std::function<bool(const core::Vec3& point, float radius, float& surface)> surface;
    // Altura de lo solido en la columna (x, z) a la altura del agua `level` o por debajo; false = no se sabe.
    std::function<bool(float x, float z, float level, float& height)> ground;
    // Cambia con los bloques.
    std::function<std::uint64_t()> version;
};
void setBlockWater(BlockWater source);
const BlockWater& blockWater();

void registerWaterComponents();

}  // namespace cramion::water

#endif  // CRAMION_CORE_WATER_H
