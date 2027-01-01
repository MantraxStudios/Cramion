#ifndef CRAMION_CORE_ECS_RENDER_SYNC_H
#define CRAMION_CORE_ECS_RENDER_SYNC_H

// Puente entre el mundo (ECS) y CramionFX: cada frame lleva las entidades a
// scene::Scene (modelos, actores, luces, sol) y los componentes de entorno al
// VulkanRenderer (cielo, clima, post-proceso).
//
// Es el unico dueño de la scene::Scene que recibe: al empezar a usarlo (o al
// cambiar de escena/proyecto) llamar a reset().
//
// Orden por frame:
//   scene.update(input, dt);        // camara del editor, sol
//   sync.sync(world, scene, renderer, dt);
//   renderer.drawFrame(scene);

#include "CramionCore/anim/FootPlacement.h"
#include "CramionCore/anim/Inertialization.h"
#include "CramionCore/anim/MotionMatching.h"
#include "CramionCore/asset/SurfaceShader.h"
#include "CramionCore/asset/AssetManager.h"
#include "CramionCore/asset/MaterialAsset.h"
#include "CramionCore/ecs/AnimatorController.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/environment/Environment.h"
#include "CramionCore/foliage/TreeSlots.h"
#include "CramionCore/jobs/JobSystem.h"
#include "CramionCore/terrain/Terrain.h"
#include "CramionCore/anim/Humanoid.h"
#include "CramionCore/anim/Procedural.h"
#include "CramionCore/anim/Creature.h"
#include "CramionCore/anim/AnimationLod.h"
#include "CramionCore/anim/PhysBones.h"
#include "CramionCore/water/Ripples.h"
#include "CramionCore/water/Water.h"

#include <filesystem>
#include <functional>
#include <CramionFX/CramionFX.h>

#include <future>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <chrono>

namespace cramion::gfx {
struct PreparedTerrain;  // VulkanRenderer.h: un terreno preparado en otro hilo
}

namespace cramion::foliage {
struct FoliageWater;  // Foliage.h: agua donde no crecen arboles
}

namespace cramion::physics {
struct Cloth;
struct SoftBody;
struct SoftBodyMesh;
}

namespace cramion::ecs {

// Video sobre los materiales de un objeto (RenderSync::setVideoOverride).
// texture -1 = ninguno. La intensidad no entra en la clave de la variante.
struct VideoMaterialOverride {
    int slot = -1;
    int property = 0;  // 0 Emision, 1 Color, 2 Ambas
    std::int32_t texture = -1;
    float intensity = 1.0f;
};

class RenderSync {
public:
    struct Options {
        // La vista usa la Camera principal del mundo (vista de juego). Si es
        // false (vista de escena del editor), la camara de scene::Scene no se
        // toca.
        bool apply_main_camera = false;
        // Dibujar las camaras con Target Texture (Render Textures). La segunda
        // vista del editor no (ya lo hizo la principal este frame).
        bool render_textures = true;
        // Otra camara que tambien se dibuja este frame (el editor, con la Escena
        // y el Juego a la vista a la vez): las animaciones van al ritmo que pida
        // la que las ve mas cerca.
        const scene::Camera* other_view = nullptr;
        // Pantalla de carga: ningun modelo se sube hasta que estan los shaders de los
        // materiales. Al llegar uno, las variantes que lo usan se rehacen, y lo que ya
        // estaba en la GPU habia que subirlo otra vez (en TITAN OF FURY, 9 de los 20
        // segundos que tardaba en entrar).
        bool loading = false;
    };

    explicit RenderSync(assets::AssetManager& assets) : assets_(assets) {}

    // Id de una Render Texture en el renderizador (la crea si hace falta; -1
    // si no existe): la vista previa del editor.
    std::int32_t renderTextureId(const Uuid& uuid) { return renderTextureFor(uuid); }
    // Por su ruta dentro de Assets (el hueco de un material).
    std::int32_t renderTextureIdForAsset(const std::string& relative);

    // La variante de `base` con los .crmat de `overrides` (uno por hueco; Uuid
    // vacio = el material del modelo), sin anadirla a la escena: la que haria
    // un MeshRenderer con esos materiales. Para las pruebas (comparte la malla
    // con `base`, tambien con tiling).
    asset::ModelData buildMaterialVariant(const asset::ModelData& base, const std::vector<Uuid>& overrides) {
        return buildVariant(base, overrides);
    }

    // --- Video (VideoPlayer en modo Material Override) ---
    // La textura de video `texture` (id de Render Texture del renderizador)
    // en la emision, el color o los dos (`property`: 0 Emision, 1 Color, 2
    // Ambas, como video::MaterialProperty) del hueco `slot` (-1 = todos) del
    // MeshRenderer de `renderer`. Fuerza una variante del modelo aunque no
    // tenga .crmat propio. La clave de la variante lleva la textura, el hueco
    // y la propiedad, no la intensidad: la intensidad (emision blanca por
    // ella) se aplica en el sitio sin rehacer la variante. clearVideoOverride
    // devuelve el material de antes en el siguiente sync.
    void setVideoOverride(entt::entity renderer, int slot, int property, std::int32_t texture, float intensity);
    void clearVideoOverride(entt::entity renderer);
    bool hasVideoOverride(entt::entity renderer) const { return video_overrides_.contains(renderer); }
    ~RenderSync();
    RenderSync(const RenderSync&) = delete;
    RenderSync& operator=(const RenderSync&) = delete;

    // Datos de los terrenos (el editor o el juego los comparte con la fisica).
    void setTerrainStore(terrain::TerrainStore* store) { terrain_store_ = store; }

    // Streaming de terrenos a la GPU (para el informe de frames lentos):
    // teselas preparandose en otro hilo, adoptadas este frame, bytes subidos
    // este frame (adopciones y regiones cambiadas) y ms en el hilo principal.
    struct TerrainGpuStats {
        int preparing = 0;
        int adopted = 0;
        std::size_t bytes = 0;
        double main_ms = 0.0;
    };
    const TerrainGpuStats& terrainGpuStats() const { return terrain_gpu_stats_; }

    void sync(World& world, scene::Scene& scene, gfx::VulkanRenderer& renderer, float delta_seconds,
              const Options& options);
    void sync(World& world, scene::Scene& scene, gfx::VulkanRenderer& renderer, float delta_seconds) {
        sync(world, scene, renderer, delta_seconds, Options{});
    }

    // Vacia la escena de CramionFX y olvida los modelos subidos (y los
    // descarga del AssetManager para poder volver a leerlos). Incluye
    // clearSceneStreaming.
    void reset(scene::Scene& scene);
    // Cambio de escena (ver SceneReset.h): fuera de la GPU los terrenos y la
    // vegetacion de la escena anterior, y lo que se preparaba en otros hilos
    // para ella (la siembra de vegetacion en marcha no se sube nunca). Los
    // modelos se quedan (los reutiliza la escena nueva si los usa). sync()
    // lo hace solo si ve otra World::sceneGeneration.
    void clearSceneStreaming();

    // --- Correspondencia entidad <-> actor (outline y seleccion por clic) ---
    // Indice en scene.actors() del MeshRenderer de la entidad, o -1.
    int actorIndex(Entity entity) const;
    Entity entityForActor(const World& world, std::uint32_t actor) const;
    // Actores de la entidad y de todos sus descendientes (para el outline de
    // una seleccion con hijos).
    std::vector<std::uint32_t> actorIndicesInSubtree(Entity entity) const;

    // Datos de la pieza que dibuja la entidad (esqueleto y clips), o nullptr.
    // Suelo bajo un punto (IK de pies): rayo en el mundo que no cuenta a `self`
    // ni a su jerarquia. La pone el editor/el juego con su fisica.
    using GroundQuery = std::function<bool(const core::Vec3& origin, const core::Vec3& direction, float max_distance,
                                           core::Vec3& point, core::Vec3& normal, Entity self)>;
    void setGroundQuery(GroundQuery query) { ground_query_ = std::move(query); }
    // ¿El personaje de `self` esta en el suelo? (el Character Controller de
    // un antepasado): 1 si, 0 en el aire, -1 no se sabe. Con ella, al saltar
    // o caer los pies dejan de buscar el suelo al momento.
    using SupportQuery = std::function<int(Entity self)>;
    void setSupportQuery(SupportQuery query) { support_query_ = std::move(query); }

    const asset::ModelData* actorModelData(Entity entity, const scene::Scene& scene) const;

    // --- Lightmaps (.crbake v4; RenderSyncLightmaps.cpp) ---
    // Objetos con lightmap que se movieron desde el horneado (mas de 1 mm o
    // 0.1 grados): el lightmap se sigue usando, con un aviso (como Unity).
    std::size_t staleLightmaps() const { return stale_lightmaps_; }
    // Objetos que se dibujan con su lightmap (el ultimo frame).
    std::size_t lightmappedActors() const { return lightmapped_actors_; }

    // --- Mallas de los modelos que ya se dibujan ---
    // La primera vez que se dibuja una pieza, resolveModel la MUEVE del
    // AssetManager a scene::Scene (sin copiar gigas de mallas): el ModelAsset
    // del AssetManager se queda con un ModelData vacio de esa pieza. Quien
    // necesite la geometria, los materiales o los huesos de un modelo de la
    // escena debe pedirlos por aqui (todo en el hilo principal; los punteros
    // valen hasta reset()).
    //
    // La pieza base (sin las variantes de material) de `uuid` en la escena,
    // con sus vertices en el espacio de su nodo; nullptr si aun no se dibujo.
    const asset::ModelData* partModelData(const Uuid& uuid, int part, const scene::Scene& scene) const;
    // El modelo entero: el del AssetManager (`wait`: lo carga si hace falta;
    // si no, nullptr mientras llega) con las piezas que ya pasaron a la
    // escena apuntando a su copia de la escena (sin copiar). Para usarlo al
    // momento: no guardarlo (sus piezas dejan de valer con reset()).
    std::shared_ptr<const assets::ModelAsset> completeModel(const Uuid& uuid, const scene::Scene& scene,
                                                            bool wait = true);
    // La malla de `entity` para la fisica y la navegacion: la que dibuja
    // (actorModelData); si no tiene actor, su pieza base en la escena; y si
    // no se dibuja (oculta o en el lote estatico del juego exportado), la del
    // AssetManager si el modelo ya esta en memoria (sin leer el disco).
    const asset::ModelData* collisionModelData(Entity entity, const scene::Scene& scene) const;

    // Las texturas (perezosas: ruta o receta) de todos los materiales del
    // proyecto, como las usarian: para comprimirlas al abrir el proyecto.
    std::vector<asset::TextureData> materialTextureSources();
    // Quedan variantes de material por hacer (unas pocas por frame): la
    // pantalla de carga espera a que terminen.
    bool materialVariantsPending() const { return variant_waiting_; }
    // Algun .crshader de los materiales vistos aun se esta compilando.
    bool surfaceShadersPending() const;

    // Lo que se va a dibujar mas tarde (World Partition: lo que al empezar esta
    // lejos y aun no esta en el mundo). Mientras se juega, un poco en cada frame:
    // se lee el modelo y se le ponen sus materiales, sin subirlo a la GPU (el
    // streaming lo sube cuando se ve). Cuando llega su celda ya esta. Una lista
    // vacia olvida lo que quedara por hacer.
    struct Look {
        assets::AssetRef model;
        int part = 0;
        std::vector<assets::AssetRef> materials;
    };
    void prepareLater(std::vector<Look> looks);
    std::size_t preparingLater() const { return later_.size() - later_next_; }
    // Los modelos se leen en segundo plano (render.streaming.AsyncModels): si no,
    // lo que falte al llegar a un sitio congela el frame y mejor tenerlo todo antes.
    static bool readsInBackground();

    // Animator Controllers (.cranimator) en uso: se leen una vez; el editor
    // llama a reload... al guardarlos para que el cambio se vea al momento.
    std::shared_ptr<const AnimatorController> animatorController(const Uuid& uuid);
    void reloadAnimatorController(const Uuid& uuid);
    // Vuelve a leer los eventos y curvas de los clips de los modelos
    // (<modelo>.crdata.crclipmeta) la proxima vez que se usen: lo llama el
    // editor al guardarlos desde la ventana de clips.
    void reloadClipMeta();
    // Vuelve a leer las mascaras de huesos (.crmask) de las capas la proxima
    // vez que se usen: el editor lo llama cuando un .crmask cambia en disco.
    void reloadBoneMasks();
    // Ventana de clips: el .cranim del que salio el clip `clip` del modelo del
    // actor (vacio = es de dentro del modelo) y poner al momento sus eventos,
    // curvas y secciones en el clip ya cargado (sin esperar a releerlo).
    Uuid actorClipAsset(Entity entity, int clip) const;
    void setActorClipMeta(Entity entity, int clip, const ClipMeta& meta, scene::Scene& scene);

    // Bases de Motion Matching (.crmmdb) en uso: se leen una vez; el editor
    // llama a reloadMotionDatabase() al guardarlas (se rehacen sus rasgos).
    std::shared_ptr<const anim::MotionDatabaseAsset> motionDatabase(const Uuid& uuid);
    void reloadMotionDatabase(const Uuid& uuid);
    // Rasgos que usa ahora el Motion Matching de `e` (nullptr si aun no hay).
    std::shared_ptr<const anim::MotionFeatures> motionFeaturesOf(Entity e) const;

    // Materiales (.crmat) en uso: se leen una vez. El editor llama a
    // reloadMaterial() al guardarlos: los colores y factores cambian en vivo;
    // texturas, tiling o modo rehacen los modelos que lo usan.
    std::shared_ptr<const assets::MaterialAsset> material(const Uuid& uuid);
    // `from_disk`: cambio fuera del editor (recarga en caliente): los modelos
    // que se rehacen suben en los hilos de streaming (se ve el de antes hasta
    // que estan), no en el hilo principal.
    void reloadMaterial(const Uuid& uuid, bool from_disk = false);
    // Igual, con los datos ya en memoria (el editor mientras se edita).
    void updateMaterial(const Uuid& uuid, const assets::MaterialAsset& data);

    // --- Recarga en caliente de assets cambiados en disco (el editor, con su
    // vigilante de carpetas). Nada espera a la GPU ni lee el disco en el hilo
    // principal: lo nuevo llega en otro hilo y se cambia en el sitio en un
    // sync() posterior (mismos indices de modelo: los actores siguen valiendo).
    //
    // El .crdata de un modelo: se relee con el streaming de modelos y sus
    // piezas y variantes de material se cambian y se vuelven a subir en los
    // hilos de streaming. Las animaciones de sus objetos empiezan de nuevo.
    void reloadModel(const Uuid& uuid);
    // Un .cranim: se relee para cada modelo que lo usa y se cambia su clip.
    void reloadAnimationClip(const Uuid& uuid);
    // Una imagen de Assets (ruta relativa con '/'): los .crmat que la usan
    // rehacen sus variantes y la GPU deja de compartir la textura vieja.
    // Devuelve cuantos materiales la usan.
    int reloadTextureFile(const std::string& relative);
    // Un cielo HDR (.crdata) cambio en disco: si es el que se ve, se vuelve a
    // cargar en la siguiente sincronizacion (el AssetManager lo extrae otra
    // vez: el .crdata es mas nuevo que su copia). Si habia fallado, se reintenta.
    void reloadEnvironment(const Uuid& uuid) {
        if (loaded_environment_ == uuid) loaded_environment_ = {};
        if (failed_environment_ == uuid) failed_environment_ = {};
    }
    // Queda alguna recarga por llegar.
    bool reloadsPending() const { return !model_reloads_.empty() || !clip_reloads_.empty() || !clip_reload_requests_.empty(); }

    // Shaders de superficie del usuario (.crshader, ruta dentro de Assets): se
    // compilan la primera vez que un material los usa. Devuelve su id en el
    // renderizador (-1 si no compila: el material usa el shader estandar).
    std::int32_t surfaceShader(const std::string& path);
    // Recompila los .crshader que cambiaron en disco (al guardarlos) y rehace
    // los materiales que los usan. Devuelve cuantos cambiaron.
    int reloadSurfaceShaders();
    // El shader leido (sus propiedades, para el editor de materiales) y su
    // ultimo error (vacio si compila).
    const assets::SurfaceShaderSource* surfaceShaderSource(const std::string& path);
    std::string surfaceShaderError(const std::string& path) const;
    // Compilado pero aun sin renderizador: se instala en el primer sync().
    bool surfaceShaderAwaitingRenderer(const std::string& path) const;
    // Modelos distintos que se dibujan (las variantes con materiales tambien):
    // los objetos que comparten uno se agrupan en las mismas llamadas.
    std::size_t variantCount() const { return variants_.size(); }

    // El asset de un modelo ya cargado (nodos, nombres de animaciones; sus
    // piezas dibujadas estan vacias: para las mallas, completeModel).
    std::shared_ptr<const assets::ModelAsset> modelAsset(const Uuid& uuid) const;

    // --- RAM (platform/MemoryPressure.h; hilo principal, fuera de sync) ---
    // Lo que ocupan en la CPU las mallas y texturas de la escena (las que
    // RenderSync movio alli). La geometria compartida (las variantes de
    // material usan la del original) cuenta una vez; las texturas que copian
    // del original, cada una (son copias).
    std::uint64_t sceneModelBytes(const scene::Scene& scene) const;
    // Deja de guardar el asset (loaded_) de los modelos que no dibuja ninguna
    // instancia en el ultimo sync, para que el AssetManager pueda soltarlos
    // (presupuesto o memoria baja). Lo que ya esta en la escena se queda y
    // sus instancias, si vuelven, no necesitan el asset; una pieza nueva se
    // vuelve a pedir al AssetManager. Devuelve cuantos.
    std::size_t releaseUnusedModels();
    // Memoria baja o presupuesto: suelta ya de la RAM las texturas de los
    // modelos de la escena sin instancias y fuera de la GPU desde hace
    // `min_unused_seconds` (lo de render.streaming.ReleaseCpuTextures, sin
    // esperar sus CpuReleaseSeconds ni su tope de modelos por pasada). Se
    // releen de su archivo al volver a la GPU. Devuelve los bytes soltados.
    std::uint64_t releaseIdleTextures(scene::Scene& scene, gfx::VulkanRenderer& renderer, float min_unused_seconds);

    // Caja en el espacio del modelo de un actor (para seleccionar con rayos).
    bool actorLocalBounds(std::uint32_t actor, core::Vec3& min, core::Vec3& max) const;

    // --- Esqueletos (scripts y el editor) ---
    // La entidad con esqueleto de `e`: ella o su primer descendiente animado
    // (que tenga `bone`, si se pide).
    Entity skinnedEntity(World& world, Entity e, const std::string* bone);
    // Matriz de mundo de un hueso (tal como se dibuja este frame).
    bool boneWorld(World& world, Entity e, const std::string& bone, core::Mat4& out);
    struct SkeletonPose {
        Entity source;                     // la pieza con el esqueleto
        std::vector<std::string> names;
        std::vector<int> nodes;            // indice en ModelData::nodes
        std::vector<core::Vec3> positions; // mundo
        std::vector<int> parents;          // indice en estas listas (-1 = raiz)
        float scale = 1.0f;                // de la entidad (metros por unidad)
    };
    // Los huesos para dibujarlos o listarlos.
    bool skeletonPose(World& world, Entity e, SkeletonPose& out);
    // Las particulas de los phys bones (para dibujarlas), o nullptr.
    const std::vector<physbone::Chain>* physBoneChains(World& world, Entity e);
    // El esqueleto (nodos y huesos) de `e` o de su pieza animada, y su escala.
    const asset::ModelData* skeletonData(World& world, Entity e, float* scale = nullptr);
    // Altura del terreno (los de este frame) en (x, z) del mundo; false sin
    // terreno debajo. Para los efectos (VfxSystem::setGroundQuery).
    bool terrainHeight(float x, float z, float& height) const { return groundHeight(x, z, height); }

    // La camara del juego (la Camera principal activa, sin Target Texture)
    // en `view`, como la pone la vista Juego (con `shake`, tambien el temblor
    // de Camera.shake). false si la escena no tiene ninguna. El MCP captura
    // con ella lo que ve el jugador sin tocar la vista del editor.
    bool gameCameraView(World& world, scene::Camera& view, bool shake = false);

private:
    struct PartKey {
        Uuid uuid;
        int part = 0;
        friend bool operator==(const PartKey&, const PartKey&) = default;
    };
    struct PartKeyHash {
        std::size_t operator()(const PartKey& k) const noexcept {
            return std::hash<Uuid>{}(k.uuid) ^ (static_cast<std::size_t>(k.part) * 0x9E3779B1u);
        }
    };
    // IK suavizado en el tiempo (por entidad): cambiar de objetivo o pisar
    // otra altura no salta de golpe; la mirada, los pies, la cadera, las
    // patas y los objetivos de manos y pies se acercan a lo pedido.
    struct IKSmoothing {
        bool look_valid = false;
        core::Vec3 look{};          // punto que se mira (mundo)
        float look_weight = 0.0f;   // peso que se aplica (sube y baja poco a poco)
        // Pies y patas en el suelo (anim/FootPlacement.h): los dos pies del
        // humanoide primero (si se apoyan) y luego las cadenas con suelo.
        ik::GroundState ground;
        std::uint64_t ground_key = 0;  // que patas son (si cambian, se empieza de cero)
        ik::GoalFollow limb[4];        // objetivo de cada mano y pie
        // Pies bloqueados (humanoide).
        struct FootLock {
            bool has_last = false;
            core::Vec3 last{};         // pie de la animacion el frame anterior (mundo)
            float floor = 0.0f;        // altura del pie apoyado (sobre la base)
            bool locked = false;
            core::Vec3 position{};     // donde se clavo (mundo)
            core::Vec3 facing{};       // delante del personaje al clavarlo (mundo)
            float weight = 0.0f;       // 0..1, sube y baja rapido
        };
        FootLock lock[2];
    };
    struct AnimationState {
        std::uint32_t model = 0;
        anim::Animator animator;
        int clip = -2;  // el que esta sonando (-2 = sin elegir aun)
        bool loop = true;
        int controller_state = -1;  // estado del controlador que sono por ultima vez
        // Con controlador: fase (0..1) del estado actual; y el anterior mientras
        // dura el fundido de la transicion.
        float phase = 0.0f;
        int fade_state = -1;
        float fade_phase = 0.0f;
        float fade_time = 0.0f;
        float fade_duration = 0.0f;
        std::uint64_t seen = 0;     // ultimo frame en que se dibujo
        bool animated = false;      // el frame anterior se animaba (hay que copiar su pose)
        IKSmoothing ik;
        // Transiciones inerciales (controlador y cambios de clip).
        anim::Inertializer inertial;
        // LOD de animacion (anim.lod.*): tiempo de los frames que no se evaluaron,
        // a que frame le toca, las poses de entre medias y si ya tuvo alguna.
        float lod_dt = 0.0f;
        anim::AnimationPace lod_pace;
        anim::PoseBlend lod_blend;
        bool lod_posed = false;
        // Las piezas de un mismo modelo van a la vez (si no, se despegan): su
        // padre, o nulo si va por su cuenta. Con rig_structure.
        entt::entity lod_group = entt::null;
        // Sin nada que lo anime (rigido, sin Animator con clips ni controlador,
        // sin tela ni Motion Matching): no se crea su Animator (un edificio no
        // lo necesita). Sus huesos son la pose de reposo del modelo
        // (restPose) y stateAnimator() lo crea si alguien pregunta por ellos
        // (sockets, consultas de huesos).
        bool rest_only = false;
        const asset::ModelData* rest_data = nullptr;
        // Cache del modelo resuelto (resolveModel + resolveVariant): con las
        // mismas entradas del MeshRenderer (modelo, pieza y materiales) y la
        // misma resolve_epoch_, el resultado es el mismo y no se busca otra vez
        // (eran varias tablas hash y un material() por hueco, por objeto y
        // frame). 0 = sin cache.
        std::uint64_t resolve_epoch = 0;
        Uuid resolve_model{};
        int resolve_part = -1;
        std::vector<Uuid> resolve_materials;
        std::uint32_t resolved = 0;
        // Esfera en el mundo (centro y radio) con la version de su Transform:
        // si no cambio, no se recalcula.
        std::uint64_t bounds_version = ~0ull;
        core::Vec3 bounds_center{};
        float bounds_radius = 0.0f;
        // gatherRig en cache (subia hasta 32 antepasados con 5 try_get cada
        // uno, dos veces por objeto y frame): los duenos de cada componente,
        // no sus punteros (el pool los mueve). Se rehace si cambia la
        // estructura del mundo o el modelo de la entidad.
        std::uint64_t rig_structure = ~0ull;
        Uuid rig_model{};
        entt::entity rig_ik = entt::null, rig_proc = entt::null, rig_skeleton = entt::null,
                     rig_physbones = entt::null, rig_ragdoll = entt::null, rig_share = entt::null;
        // Capas del Animator y montages (RenderSyncAnim.cpp): la pose por capas
        // de este frame (se evalua con las demas, en paralelo).
        anim::LayeredPosePlan plan;
        // Root motion: nodo raiz resuelto para `root_bone` (-2 = sin resolver).
        int root_node = -2;
        std::string root_bone;
        const asset::ModelData* root_model = nullptr;
    };
    // El Animator del estado (lo crea si era solo la pose de reposo) y su
    // modelo (sin crearlo).
    anim::Animator& stateAnimator(AnimationState& state);
    static const asset::ModelData* stateModel(const AnimationState& state) {
        return state.animator.model() != nullptr ? state.animator.model() : state.rest_data;
    }
    // Pose de reposo de un modelo, compartida por todo lo que no se anima.
    const anim::Animator& restPose(std::uint32_t model, const asset::ModelData& data);
    std::unordered_map<std::uint32_t, anim::Animator> rest_poses_;
    // Sube cuando algo puede cambiar el modelo resuelto de una entidad (otro
    // material, variantes olvidadas, escena nueva): invalida las caches.
    std::uint64_t resolve_epoch_ = 1;
    // Por hueco de scene.actors(): sus huesos son la pose de reposo de su
    // modelo (no hace falta copiarlos otra vez).
    std::vector<std::uint8_t> actor_rest_;
    // Por modelo de la escena: alguna entidad lo dibuja tal cual (sin
    // variante). Si no, y tiene variantes, es "solo base de variantes"
    // (Scene::setVariantBaseOnly): el renderizador no lo sube.
    std::vector<std::uint8_t> model_direct_use_;
    // Las vistas que se dibujan este frame (la del juego o la del editor, la
    // otra del editor y las Render Textures): con ellas se decide cada cuantos
    // frames se anima cada personaje (anim::animationInterval).
    void gatherLodViews(World& world, const scene::Scene& scene, const gfx::VulkanRenderer& renderer,
                        const Options& options);
    std::vector<anim::LodView> lod_views_;
    float lod_frame_seconds_ = 0.0f;  // lo que dura un frame (media)
    // Toca evaluar la pose de `e` en este frame. `interval`: cada cuantos va.
    bool animationDue(const Entity& e, AnimationState& state, int& interval);
    // Lo decidido para las piezas de un modelo (la primera que pasa decide).
    struct LodGroup {
        std::uint64_t frame = 0;
        anim::AnimationPace pace;
        int interval = 1;
        bool due = true;
    };
    std::unordered_map<entt::entity, LodGroup> lod_groups_;
    std::vector<core::Mat4> lod_bones_;
    // Un nodo del esqueleto como se esta viendo (con las poses intermedias): lo
    // que cuelga de un hueso va con el.
    static core::Mat4 shownGlobal(AnimationState& state, int node);
    std::size_t anim_lod_evaluated_ = 0;
    std::size_t anim_lod_skipped_ = 0;
    struct ClipKey {
        std::uint32_t model = 0;
        Uuid clip;
        friend bool operator==(const ClipKey&, const ClipKey&) = default;
    };
    struct ClipKeyHash {
        std::size_t operator()(const ClipKey& k) const noexcept {
            return std::hash<Uuid>{}(k.clip) ^ (static_cast<std::size_t>(k.model) * 0x9E3779B1u);
        }
    };
    // Indice en ModelData::animations de un .cranim (se anade al modelo la
    // primera vez), o -1. Con streaming el .cranim se lee en segundo plano:
    // mientras tanto tambien -1 (clipPending() dice si es eso).
    int externalClip(std::uint32_t model, const Uuid& clip, scene::Scene& scene);
    bool clipPending(std::uint32_t model, const Uuid& clip) const {
        return pending_clips_.contains(ClipKey{model, clip});
    }
    // Clip por nombre (estados, hijos de Blend Tree, capas y montages sin
    // uuid): el del modelo que se llama asi o, si el modelo no tiene ninguno,
    // el .cranim del proyecto con ese nombre de archivo, como si lo nombrara
    // por su uuid (se anade al modelo con externalClip). Antes solo valian los
    // del modelo y los .cranim que otro controlador ya habia anadido: un
    // .cranim nuevo nombrado solo por nombre daba la pose de reposo. -1 si no
    // hay o si aun se lee (namedClipPending).
    int namedClip(std::uint32_t model, const std::string& name, scene::Scene& scene);
    // El .cranim de ese nombre se esta leyendo para ese modelo (lo pide si
    // aun no lo estaba): el estado espera con la pose actual.
    bool namedClipPending(std::uint32_t model, const std::string& name, scene::Scene& scene);
    // UUID del .cranim del proyecto con ese nombre de archivo (sin extension).
    Uuid clipAssetByName(const std::string& name);
    // Pide en segundo plano todos los clips sueltos de un controlador para un
    // modelo (al verlo por primera vez): llegan antes de que los necesite.
    void prefetchClips(std::uint32_t model, const Uuid& controller_uuid, const AnimatorController& controller,
                       scene::Scene& scene);
    // Motion Matching (RenderSyncMotion.cpp): elige el fotograma y deja la
    // pose en state.animator. Waiting = sus clips aun se leen (no se dibuja).
    enum class MotionStep { None, Waiting, Posed };
    MotionStep updateMotionMatching(Entity e, anim::MotionMatching& mm, std::uint32_t model,
                                    const asset::ModelData& data, AnimationState& state, scene::Scene& scene,
                                    float delta_seconds);

    // --- Capas, montages, eventos, curvas y root motion (RenderSyncAnim.cpp) ---
    // Eventos y curvas de los clips de dentro de un modelo: su archivo lateral
    // (<modelo>.crdata.crclipmeta), leido una vez por modelo de la escena.
    void ensureClipMeta(std::uint32_t model, const Uuid& model_uuid, scene::Scene& scene);
    std::unordered_set<std::uint32_t> clip_meta_done_;
    std::unordered_set<std::uint32_t> clip_meta_applied_;  // con archivo lateral puesto (recarga: lo que falte se quita)
    // Peso por nodo de la mascara de una capa (en cache por controlador, capa y modelo).
    std::shared_ptr<const std::vector<float>> layerMask(const AnimatorController& controller, int layer,
                                                        std::uint32_t model, const asset::ModelData& data);
    struct LayerMaskEntry {
        const AnimatorController* owner = nullptr;
        const asset::ModelData* data = nullptr;
        std::shared_ptr<const std::vector<float>> weights;
    };
    std::unordered_map<std::uint64_t, LayerMaskEntry> layer_masks_;
    // Nodo raiz del root motion (cache en el estado).
    static int rootMotionNode(AnimationState& state, const asset::ModelData& data, const std::string& bone);
    // Capas de encima, montage, eventos y curvas sobre las muestras de la base
    // (ya en state.plan.base). `resolve` da el clip de un estado. Devuelve true
    // si hay algo encima de la base (entonces la pose es evaluateLayered).
    bool buildAnimationLayers(Entity e, Animator& animator, const AnimatorController* controller,
                              AnimationState& state, std::uint32_t model, const asset::ModelData& data,
                              scene::Scene& scene, float dt, const AnimatorSyncSource& base_sync,
                              std::size_t base_current_begin);
    std::vector<anim::ClipSample> layer_samples_;
    std::vector<std::uint32_t> fired_events_;

    std::optional<std::uint32_t> resolveModel(const assets::AssetRef& ref, int part,
                                              scene::Scene& scene, bool& added);
    using VideoOverride = VideoMaterialOverride;
    std::unordered_map<entt::entity, VideoOverride> video_overrides_;
    // El modelo `base` con los materiales de `overrides` (una variante por
    // combinacion, compartida por todos los objetos que la usan) y, si hay,
    // el video de `video`.
    std::uint32_t resolveVariant(std::uint32_t base, const std::vector<assets::AssetRef>& overrides,
                                 scene::Scene& scene, bool& added, const VideoOverride* video = nullptr);
    asset::ModelData buildVariant(const asset::ModelData& base, const std::vector<Uuid>& overrides,
                                  const VideoOverride& video = VideoOverride{});
    // La intensidad del video en los huecos de la variante `variant` (en el
    // sitio, sin rehacerla).
    void applyVideoIntensity(std::uint32_t variant_model, const VideoOverride& video, scene::Scene& scene,
                             gfx::VulkanRenderer& renderer);
    // Mallas creadas por codigo (MeshRenderer::mesh): su modelo en la escena,
    // rehecho (y subido solo el) cuando cambia su version.
    std::optional<std::uint32_t> resolveRuntimeMesh(const std::shared_ptr<Mesh>& mesh, scene::Scene& scene,
                                                    gfx::VulkanRenderer& renderer);
    void forgetVariantsOf(std::uint32_t base);
    void releaseRuntimeMeshes();
    void applyMaterialChanges(scene::Scene& scene, gfx::VulkanRenderer& renderer);
    void syncActors(World& world, scene::Scene& scene, gfx::VulkanRenderer& renderer,
                    float delta_seconds);
    // Lo activo en la jerarquia, en profundidad (el orden de la Jerarquia).
    // Se rehace solo si cambia la estructura del mundo, la escena o el activo
    // de alguna entidad: antes eran cinco recorridos completos por frame
    // (actores, luces, camara principal, agua y Render Textures), cada uno
    // con un try_get<EntityInfo> y un get<Hierarchy> por entidad.
    const std::vector<entt::entity>& activeOrder(World& world);
    // Las entidades activas que tienen alguno de los componentes T, en el
    // orden de activeOrder (se recorren los pools de T, no el mundo entero).
    template <typename... T, typename Fn>
    void forEachActiveWith(World& world, Fn&& fn);
    struct ActiveSlot {
        entt::entity handle = entt::null;
        std::uint32_t order = 0;
    };
    std::vector<entt::entity> active_order_;
    std::vector<ActiveSlot> active_slots_;  // por indice de entidad (entt::to_entity)
    const World* active_world_ = nullptr;
    std::uint64_t active_structure_ = ~0ull;
    std::uint64_t active_generation_ = ~0ull;
    std::uint64_t active_flags_ = 0;  // firma de las entidades desactivadas
    std::vector<std::pair<std::uint32_t, entt::entity>> active_scratch_;
    // v42: dentro de un sync() nadie activa ni desactiva entidades a mano: la
    // firma de `active` (miles de EntityInfo) se mira una vez y no en cada
    // consulta (actores, luces, camaras, agua, Render Textures).
    bool active_in_sync_ = false;
    bool active_checked_ = false;
    std::uint64_t active_rebuilds_ = 0;  // sube cada vez que se rehace active_order_
    // RAM: los modelos fuera de la GPU y sin instancias durante
    // render.streaming.CpuReleaseSeconds sueltan los pixeles de sus texturas
    // releibles (con archivo); vuelven perezosas. Una pasada por segundo.
    void releaseIdleModelMemory(scene::Scene& scene, gfx::VulkanRenderer& renderer);
    std::vector<std::chrono::steady_clock::time_point> model_unused_since_;  // por modelo; {} = en uso
    std::chrono::steady_clock::time_point cpu_release_at_{};
    std::uint64_t cpu_released_bytes_ = 0;
    void syncLightsAndEnvironment(World& world, scene::Scene& scene,
                                  gfx::VulkanRenderer& renderer);
    void syncCamera(World& world, scene::Scene& scene);
    // Contornos de juego (componente Outline) y la mascara reactiva de DLSS
    // (RM-capas, RenderSyncLayers.cpp). Antes de las Render Textures.
    void syncOutlines(World& world, gfx::VulkanRenderer& renderer, float delta_seconds);
    float outline_clock_ = 0.0f;  // segundos (pulso de los contornos)
    void syncTerrains(World& world, gfx::VulkanRenderer& renderer, const core::Vec3& eye);
    core::Vec3 grass_eye_{};  // camara: los que apartan la hierba, los mas cercanos
    // Sistema de ambiente (environment/Environment.h): segundos del frame
    // (0 = segunda vista del editor) y lo aplicado (viento, estacion y nieve
    // de la hierba y los arboles).
    float environment_delta_ = 0.0f;
    environment::EnvironmentFrame environment_frame_;
    // Terrenos de este frame (para saber si bajo la camara hay suelo o agua).
    struct TerrainSample {
        std::shared_ptr<terrain::TerrainData> data;
        terrain::Terrain terrain;
        core::Vec3 origin{};
    };
    std::vector<TerrainSample> terrain_samples_;
    bool groundHeight(float x, float z, float& height) const;
    void syncWaterGround(World& world, const core::Vec3& camera_position);
    void syncWater(World& world, gfx::VulkanRenderer& renderer, float delta_seconds,
                   const core::Vec3& camera_position);
    struct RiverMesh {
        std::uint64_t hash = 0;
        std::uint64_t version = 0;
        // Compartidas con gfx::WaterBodyDesc y WaterPass: la cinta no se copia
        // cada frame (eran ~8 MB por frame en Keryan).
        std::shared_ptr<const std::vector<gfx::WaterVertex>> vertices;
        std::shared_ptr<const std::vector<std::uint32_t>> indices;
        // Linea central (paso 1 m) y su caja: la camara bajo el agua y las
        // ondas la consultan sin rehacerla en cada llamada.
        std::shared_ptr<const water::RiverLine> line;
    };
    std::unordered_map<entt::entity, RiverMesh> rivers_;
    // Donde se pisan los tramos: metros desde el principio y desde el final, y su largo (w), por orden.
    std::vector<core::Vec4> river_joints_;
    std::uint64_t river_joints_key_ = 0;
    // Cinematica inversa: humanoide de cada modelo (sus huesos y ejes).
    struct HumanoidInfo {
        humanoid::Map map;
        std::vector<core::Mat4> rest;
        core::Vec3 up{0.0f, 1.0f, 0.0f};
        core::Vec3 forward{0.0f, 0.0f, 1.0f};
        creature::Rig rig;  // cualquier esqueleto: patas, cabeza, delante
    };
    std::unordered_map<std::uint32_t, HumanoidInfo> humanoids_;
    // Animacion procedural: lo que se simula por entidad (muelles, pies) y
    // su movimiento (velocidad y aceleracion para inclinarse).
    struct ProceduralState {
        std::uint64_t signature = 0;
        std::uint32_t model = 0;
        std::vector<procedural::SpringChain> springs;
        std::vector<procedural::Leg> legs;
        int body = -1;
        core::Vec3 last_position{};
        core::Vec3 velocity{};
        core::Vec3 acceleration{};
        float time = 0.0f;
        bool has_last = false;
    };
    std::unordered_map<entt::entity, ProceduralState> procedural_;
    void applyProceduralBefore(World& world, Entity entity, const ProceduralAnimation& proc, anim::Animator& animator,
                               const asset::ModelData& data, std::uint32_t model, float delta_seconds);
    void applyProceduralSprings(Entity entity, const ProceduralAnimation& proc, anim::Animator& animator,
                                const asset::ModelData& data, std::uint32_t model, float delta_seconds);
    GroundQuery ground_query_;
    SupportQuery support_query_;
    const HumanoidInfo& humanoidInfo(std::uint32_t model, const asset::ModelData& data);
    // Esqueletos: que componentes afectan a una pieza (en ella o en un
    // antepasado) y la pose compartida entre las piezas de un mismo modelo.
    struct RigComponents {
        const InverseKinematics* ik = nullptr;
        const ProceduralAnimation* proc = nullptr;
        const Skeleton* skeleton = nullptr;
        const PhysBones* physbones = nullptr;
        Ragdoll* ragdoll = nullptr;
        entt::entity ragdoll_owner = entt::null;
        entt::entity share = entt::null;  // dueno en un antepasado: las piezas comparten la pose
        bool drive = false;               // hay sockets que mueven huesos de esta pieza
        bool any() const {
            return (ik != nullptr && ik->enabled) || (proc != nullptr && proc->enabled) || skeleton != nullptr ||
                   (physbones != nullptr && physbones->enabled) || ragdoll != nullptr || drive;
        }
    };
    RigComponents gatherRig(Entity e);
    // gatherRig con la cache de AnimationState (ver rig_structure).
    RigComponents cachedRig(Entity e, AnimationState& state);
    // Muestras y pesos de la maquina de estados (se vacian y se reutilizan).
    std::vector<anim::ClipSample> clip_samples_;
    std::vector<anim::ClipSample> clip_samples_before_;
    std::vector<float> blend_weights_;
    struct SharedPose {
        std::uint64_t frame = 0;
        std::vector<core::Mat4> locals;
    };
    std::unordered_map<entt::entity, SharedPose> shared_poses_;
    bool copySharedPose(const RigComponents& rig, anim::Animator& animator, const asset::ModelData& data);
    void storeSharedPose(const RigComponents& rig, anim::Animator& animator);
    void applyBoneOverrides(const Skeleton& skeleton, anim::Animator& animator, const asset::ModelData& data);
    void applyDriveSockets(World& world, Entity entity, anim::Animator& animator, const asset::ModelData& data);
    struct PhysBoneState {
        std::uint64_t signature = 0;
        std::vector<physbone::Chain> chains;
    };
    std::unordered_map<entt::entity, PhysBoneState> physbones_;
    void applyPhysBones(World& world, Entity entity, const PhysBones& bones, anim::Animator& animator,
                        const asset::ModelData& data, float delta_seconds);
    struct RagdollTips {
        std::vector<int> tips;
        std::vector<float> lengths;  // modelo
    };
    std::unordered_map<entt::entity, RagdollTips> ragdoll_tips_;
    void applyRagdoll(Entity entity, Ragdoll& ragdoll, anim::Animator& animator, const asset::ModelData& data,
                      float delta_seconds);
    // Bone Socket -> la pieza animada que lo lleva; piezas -> sockets que
    // mueven sus huesos (del frame anterior).
    std::unordered_map<entt::entity, entt::entity> socket_sources_;
    std::unordered_map<entt::entity, std::vector<entt::entity>> drive_sockets_;
    // Bone Socket -> nodo de su hueso (findBone compara nombres; con 60-200
    // objetos de hueso cuesta). Vale si es el mismo modelo, el mismo nombre
    // pedido y el nodo sigue llamandose igual (tras recargar un asset su
    // direccion puede repetirse). Se vacia con reset().
    struct SocketBone {
        const asset::ModelData* model = nullptr;
        std::string bone;
        std::string node_name;
        int node = -1;
    };
    std::unordered_map<entt::entity, SocketBone> socket_bones_;
    int socketBone(entt::entity socket, const asset::ModelData& data, const std::string& bone);
    void updateSockets(World& world, scene::Scene& scene);
    // Donde esta `target` (mundo) si cuelga de un hueso de este mismo personaje, con la pose de este frame: el
    // guardamanos del arma que lleva en la otra mano. updateSockets lo deja donde estaba el hueso el frame anterior.
    bool carriedByBone(Entity entity, Entity target, const ik::Pose& pose, const asset::ModelData& data,
                       core::Mat4& out) const;
    void applyInverseKinematics(World& world, Entity entity, const InverseKinematics& ik, anim::Animator& animator,
                                const asset::ModelData& data, std::uint32_t model, IKSmoothing& smooth,
                                float delta_seconds);
    // Ondas de lo que se mueve por el agua: donde estaba cada cuerpo en el
    // ultimo paso (su velocidad y cuanto tenia bajo el agua). Las ondas las
    // mueve la GPU (gfx::WaterField) a 60 pasos por segundo.
    struct RippleState {
        core::Vec3 center{};
        float submerged = 0.0f;
        float walked = 0.0f;  // m andados (el ritmo de los pasos)
        float pace = 0.0f;    // m/s en planta y respecto al agua, media de la ultima decima de segundo
    };
    // (entt::storage: un hueco por entidad; vaciarlo no suelta la memoria)
    entt::storage<RippleState> ripple_previous_;
    // Agua de este frame (rio: con su linea en cache). Sin cuerpo: la de bloques.
    struct RippleWater {
        const water::WaterBody* body = nullptr;
        core::Mat4 matrix = core::Mat4::identity();
        std::shared_ptr<const water::RiverLine> line;
        entt::entity entity = entt::null;
        float camera_above = 1000.0f;  // m de la camara sobre su superficie (1000 = no esta en ella)
    };
    // La mas cercana a la camara: la del mapa del fondo y las ondas.
    entt::entity water_near_ = entt::null;
    bool water_near_blocks_ = false;
    void joinRivers(const std::vector<RippleWater>& waters, std::vector<gfx::WaterBodyDesc>& bodies);
    void gatherRipples(World& world, float delta_seconds, const core::Vec3& camera_position, const RippleWater& water,
                       gfx::WaterFieldDesc& field);
    // Las olas del oceano de este frame, calculandose en otro hilo (prepareOcean).
    std::vector<jobs::JobHandle> ocean_jobs_;
    // Contenedores de gatherRipples: se vacian y se reutilizan (antes se
    // creaban en cada frame).
    entt::storage<RippleState> ripple_positions_;
    // Lo que hace falta de cada objeto cerca del agua, medido entre todos los hilos.
    struct RippleShape {
        entt::entity entity = entt::null;
        entt::entity root = entt::null;  // su personaje o el Rigidbody mas arriba (o el mismo)
        std::uint32_t actor = 0;         // solo lo que se mueve sin collider
        bool used = false;               // false = no cuenta (trigger, inactivo, lejos...)
        bool own_shape = false;
        bool round = false;
        bool placed = false;             // `corners` ya esta: su matriz estaba calculada
        core::Vec3 min{};
        core::Vec3 max{};
        std::array<core::Vec3, 8> corners{};  // de su caja, en el mundo
    };
    std::vector<RippleShape> ripple_shapes_;
    // Un cuerpo de verdad: los colliders de un mismo Rigidbody o personaje, juntos.
    struct RippleGroup {
        entt::entity root = entt::null;
        core::Vec3 axis{1.0f, 0.0f, 0.0f};
        float min_u = 1e30f, max_u = -1e30f, min_v = 1e30f, max_v = -1e30f;
        float bottom = 1e30f, top = -1e30f;
        bool round = false;
        bool walker = false;
        bool fallback = false;  // sin forma propia: la de su modelo
        std::uint32_t layer_bit = 1u;
    };
    std::vector<RippleGroup> ripple_groups_;
    entt::storage<std::uint32_t> ripple_group_of_;
    // Donde esta cada uno respecto al agua.
    struct RippleSurface {
        core::Vec3 center{};
        float half_u = 0.0f;
        float half_v = 0.0f;
        float big = 0.0f;
        float away = 0.0f;   // m de la camara a su borde
        float rest = 0.0f;   // el agua en reposo ahi
        float level = 0.0f;  // y con sus olas
        enum class State : std::uint8_t { Out, Above, Below, Touching } state = State::Out;
    };
    std::vector<RippleSurface> ripple_surfaces_;
    // Entidades candidatas (de varias vistas, ordenadas y sin repetidos).
    std::vector<entt::entity> ripple_candidates_;
    // Lo que se mueve sin collider tambien deja ondas: que actores han cambiado de sitio hace poco
    // (uno por hueco: los frames que le quedan) y la version del Transform de quien los lleva, para
    // saber si va con el.
    static constexpr std::uint8_t kMovedFrames = 60;
    std::vector<std::uint8_t> actor_moved_;
    entt::storage<std::uint64_t> ripple_versions_;
    entt::storage<std::uint64_t> ripple_versions_now_;
    std::uint64_t river_version_ = 0;
    void destroyTerrains();

    // Render Textures (.crrt): una por archivo, creada al usarla (camara con
    // Target Texture o material que la lee) con el tamano del asset. Si el
    // archivo cambia (otro tamano) se rehace.
    struct RenderTextureGpu {
        std::int32_t id = -1;
        std::filesystem::file_time_type stamp{};
    };
    std::unordered_map<std::string, RenderTextureGpu> render_textures_;  // por ruta absoluta
    std::uint64_t render_texture_checks_ = 0;
    // Ritmo de las camaras con Target Texture (render.RenderTextureInterval):
    // frames contados y las texturas ya dibujadas alguna vez (la primera vez
    // se dibujan sin esperar su turno).
    std::uint64_t render_texture_frame_ = 0;
    std::unordered_set<std::int32_t> render_textures_drawn_;
    std::int32_t renderTextureForPath(const std::filesystem::path& file);
    std::int32_t renderTextureFor(const Uuid& uuid);
    void refreshRenderTextures();
    void renderCameraTextures(World& world, scene::Scene& scene, gfx::VulkanRenderer& renderer);
    void destroyRenderTextures();

    // Vegetacion (foliage::Foliage): se siembra en otro hilo cuando cambia
    // algo (el componente, su posicion o el terreno al terminar un trazo) y
    // se sube entera al renderizador al terminar.
    void syncFoliage(World& world, gfx::VulkanRenderer& renderer);
    // La siembra va en un job (Background) y deja su resultado aqui.
    jobs::JobHandle foliage_job_;
    std::shared_ptr<std::vector<gfx::FoliageInstance>> foliage_result_;
    std::uint64_t foliage_signature_ = 0;      // lo que hay en la GPU
    std::uint64_t foliage_job_signature_ = 0;  // lo que se esta sembrando
    bool foliage_uploaded_ = false;
    std::uint64_t foliage_count_ = 0;
    std::uint64_t foliage_job_generation_ = 0;  // World::sceneGeneration de la siembra en marcha
    // Siembra por bosque, por su firma propia (parametros, posicion, agua y
    // terrenos que pisa): al entrar o salir una celda solo se siembra la
    // nueva; las demas salen de aqui. Antes cada cambio volvia a sembrar
    // todos los bosques cargados. Se poda por antiguedad (`used`).
    struct ForestSeed {
        std::shared_ptr<const std::vector<gfx::FoliageInstance>> instances;
        std::uint64_t used = 0;
    };
    std::unordered_map<std::uint64_t, ForestSeed> foliage_forest_cache_;
    using ForestFresh = std::vector<std::pair<std::uint64_t, std::shared_ptr<const std::vector<gfx::FoliageInstance>>>>;
    std::shared_ptr<ForestFresh> foliage_fresh_;  // lo que siembra el job en marcha (para la cache)
    std::uint64_t foliage_seed_serial_ = 0;
    std::uint64_t foliage_cache_generation_ = 0;  // World::sceneGeneration de la cache
    // Las especies de todos los bosques, cada una en su hueco de la tarjeta grafica.
    // `serial` sube cuando cambia el reparto; `key`: con que especies se hizo.
    foliage::TreeSlots foliage_slots_;
    std::uint64_t foliage_slots_serial_ = 0;
    std::uint64_t foliage_slots_key_ = 0;
    // El bosque que decide los ajustes de toda la vegetacion (distancias, viento, capas
    // y aspecto). Fijo mientras siga activo: antes era el primero de la vista de EnTT, que
    // cambia con cada celda que entra o sale (rehacia los arboles y cambiaba
    // la forma de todos los del mapa al hacer streaming).
    entt::entity foliage_species_owner_ = entt::null;
    std::array<asset::TreeSpecies, foliage::TreeSlots::kPerForest> foliage_owner_species_{};  // las suyas
    std::uint64_t foliage_species_generation_ = 0;
    // Sin dueño y con un solo bosque activo distinto: se adopta solo si sigue
    // solo un rato (el editor, o el ultimo que queda). Con streaming el primer
    // bosque de una zona nueva esta solo unos frames: adoptarlo enseguida
    // cambiaba las especies (y rehacia la escena de rayos) en cada pasada.
    entt::entity foliage_lone_forest_ = entt::null;
    std::chrono::steady_clock::time_point foliage_lone_since_{};
    // Agua de la escena para la siembra (rios y lagos): se rehace solo si
    // cambia su firma y la comparten todos los bosques (antes, la linea de
    // cada rio y una copia por bosque en cada frame: ~7 MB por frame).
    std::uint64_t foliage_water_key_ = 0;
    std::uint64_t foliage_water_signature_ = 0;  // lo que aporta a la firma de la siembra
    std::uint64_t grass_water_key_ = 0;          // el agua que ya tiene la hierba (setGrassWater)
    std::shared_ptr<const std::vector<foliage::FoliageWater>> foliage_water_;
    // Firma barata de las entradas de la siembra (bosques, agua, terrenos) y
    // la firma de la siembra que salio con ellas: si no cambian, no se
    // rehace la lista de bosques cada frame.
    std::uint64_t foliage_input_ = 0;
    bool foliage_input_valid_ = false;
    std::uint64_t foliage_last_signature_ = 0;
    // World::sceneGeneration de lo que hay en la GPU (0 = aun nada).
    std::uint64_t scene_generation_ = 0;

public:
    // Arboles de la vegetacion en la GPU (0 si no hay o aun se siembran).
    std::uint64_t foliageCount() const { return foliage_count_; }
    bool foliageGenerating() const { return foliage_job_ != nullptr; }

private:

    // Preparacion de un terreno en la GPU en otro hilo (imagenes, staging y
    // copia con submitAsync): el job deja aqui su resultado.
    struct TerrainPrepare {
        jobs::JobHandle job;
        std::shared_ptr<gfx::PreparedTerrain> prepared;  // lo escribe el job
    };
    struct TerrainGpu {
        std::uint32_t id = 0;
        std::shared_ptr<terrain::TerrainData> data;
        std::uint32_t resolution = 0;
        std::uint32_t splat_resolution = 0;
        // createTerrain devolvio 0 con estos datos: no se reintenta cada frame
        // (vuelve a probar si cambian los datos o la tesela sale y vuelve).
        bool failed = false;
        std::chrono::steady_clock::time_point retry_after{};  // fallo pasajero: se reintenta (1 s)
        // Preparandose en otro hilo (sin id hasta adoptarlo).
        std::shared_ptr<TerrainPrepare> pending;
        // Descripcion: las capas (rutas) solo se rehacen si cambian.
        gfx::TerrainDesc desc;
        std::uint64_t layers_hash = 0;
    };
    // Preparaciones abandonadas (la tesela se fue antes de adoptarla): se
    // sueltan cuando su copia en la GPU termino (nunca se espera).
    std::vector<std::shared_ptr<TerrainPrepare>> draining_terrains_;
    TerrainGpuStats terrain_gpu_stats_{};
    void dropTerrainPrepare(std::shared_ptr<TerrainPrepare> prepare);
    terrain::TerrainStore* terrain_store_ = nullptr;
    gfx::VulkanRenderer* renderer_ = nullptr;
    // Por UUID: deshacer o parar Play recrea las entidades (otro handle) y el
    // terreno no se vuelve a subir a la GPU.
    std::unordered_map<Uuid, TerrainGpu> terrains_;

    assets::AssetManager& assets_;

    std::unordered_map<PartKey, std::uint32_t, PartKeyHash> models_;
    std::unordered_map<Uuid, std::shared_ptr<const assets::ModelAsset>> loaded_;
    // Los que tienen piezas en la escena (tambien los soltados de loaded_ por
    // releaseUnusedModels): reset() los descarga del AssetManager y la
    // recarga en caliente los rehace.
    std::unordered_set<Uuid> placed_;
    std::unordered_set<Uuid> failed_;
    std::vector<anim::Aabb> model_bounds_;  // por indice de modelo de la escena

    std::unordered_map<entt::entity, AnimationState> animations_;
    std::unordered_map<Uuid, std::shared_ptr<const AnimatorController>> controllers_;
    std::unordered_set<Uuid> failed_controllers_;
    std::unordered_map<ClipKey, int, ClipKeyHash> external_clips_;
    // Clips sueltos que se estan leyendo en segundo plano (streaming de
    // animaciones) y los controladores ya precargados por modelo.
    std::unordered_map<ClipKey, std::future<std::optional<asset::AnimationClip>>, ClipKeyHash> pending_clips_;
    std::unordered_set<ClipKey, ClipKeyHash> prefetched_controllers_;
    // Nombre de archivo de cada .cranim del proyecto -> su UUID (clipAssetByName).
    // Se rehace cuando cambia el numero de assets o un UUID guardado ya no vale.
    std::unordered_map<std::string, Uuid> clip_names_;
    std::size_t clip_names_assets_ = static_cast<std::size_t>(-1);
    std::unordered_set<std::string> clip_names_warned_;
    // Motion Matching (RenderSyncMotion.cpp): bases leidas y sus rasgos por
    // modelo (la clave es {modelo, UUID de la base}).
    std::unordered_map<Uuid, std::shared_ptr<const anim::MotionDatabaseAsset>> motion_databases_;
    std::unordered_set<Uuid> failed_motion_databases_;
    std::unordered_map<ClipKey, std::shared_ptr<anim::MotionFeatures>, ClipKeyHash> motion_features_;
    // Recarga en caliente (reloadModel, reloadAnimationClip, reloadTextureFile):
    // modelos pedidos otra vez al AssetManager, clips pedidos y clips
    // releyendose (su indice en ModelData::animations), y los materiales cuyas
    // variantes se rehacen por un cambio en disco (suben en otro hilo).
    std::unordered_set<Uuid> model_reloads_;
    std::unordered_set<Uuid> clip_reload_requests_;
    struct ClipReload {
        ClipKey key;
        int index = -1;
        std::future<std::optional<asset::AnimationClip>> clip;
    };
    std::vector<ClipReload> clip_reloads_;
    std::unordered_set<Uuid> hot_materials_;
    void pollAssetReloads(scene::Scene& scene, gfx::VulkanRenderer& renderer);
    // Olvida lo que depende de la jerarquia o los clips del modelo `index`
    // (animaciones de sus objetos, poses de reposo, clips sueltos anadidos).
    void forgetModelState(std::uint32_t index);
    std::unordered_map<std::string, int> decal_textures_;  // ruta -> ranura del renderizador
    std::vector<entt::entity> actor_entities_;
    std::vector<entt::entity> previous_entities_;  // los del frame anterior (reutilizar actores)
    std::uint64_t frame_ = 0;
    std::vector<std::uint32_t> actor_models_;  // modelo de cada actor
    std::unordered_map<entt::entity, std::uint32_t> entity_actor_;

    struct MaterialEntry {
        std::shared_ptr<assets::MaterialAsset> data;
        std::uint64_t structure = 0;
    };
    std::unordered_map<Uuid, MaterialEntry> materials_;
    std::unordered_set<Uuid> failed_materials_;
    struct Variant {
        std::uint32_t base = 0;
        std::uint32_t index = 0;  // en scene.models()
        std::vector<Uuid> overrides;
        VideoOverride video{};  // texture -1 = sin video; intensity = la que tienen sus materiales
    };
    std::vector<Variant> variants_;
    // Variantes nuevas: unos milisegundos por frame (las demas esperan turno).
    bool variant_waiting_ = false;    // alguna variante espera turno
    // prepareLater: lo que falta, de later_next_ en adelante (sin modelo = hecho).
    std::vector<Look> later_;
    std::size_t later_next_ = 0;
    int later_wait_ = 0;  // frames hasta empezar
    void pumpLater(scene::Scene& scene);
    float variant_build_ms_ = 0.0f;   // gastado este frame en hacer variantes
    struct RuntimeSlot {
        std::weak_ptr<Mesh> mesh;
        std::uint64_t version = 0;
        std::uint64_t material_version = 0;
        std::string material_layout;  // texturas y repeticion (si cambian, se resube)
        std::uint32_t index = 0;  // en scene.models()
    };
    std::unordered_map<const Mesh*, RuntimeSlot> runtime_meshes_;
    std::vector<std::uint32_t> free_runtime_models_;  // huecos de mallas destruidas
    // Telas (physics::Cloth): su rejilla con un hueso por particula, por entidad.
    struct ClothSlot {
        std::string layout;
        std::uint32_t index = 0;
        std::uint64_t frame = 0;
        std::shared_ptr<const physics::SoftBodyMesh> soft_mesh;  // cuerpos blandos
    };
    std::unordered_map<entt::entity, ClothSlot> cloth_models_;
    std::optional<std::uint32_t> resolveSoftBodyModel(Entity e, const physics::SoftBody& body, scene::Scene& scene,
                                                      gfx::VulkanRenderer& renderer);
    std::optional<std::uint32_t> resolveClothModel(Entity e, const physics::Cloth& cloth, scene::Scene& scene,
                                                   gfx::VulkanRenderer& renderer);
    void releaseClothModels();
    std::unordered_set<const Mesh*> warned_meshes_;
    std::unordered_map<std::string, std::uint32_t> variant_lookup_;  // clave -> variants_
    // Para no reservar memoria cada frame al buscar la variante de cada objeto.
    std::string variant_key_;
    bool grass_interactors_sent_ = false;  // el render tiene esferas que apartan la hierba
    std::vector<Uuid> variant_slots_;
    std::unordered_set<Uuid> rebuild_materials_;  // cambio de texturas/tiling/modo
    struct SurfaceShaderEntry {
        std::int32_t id = -1;  // en el renderizador
        std::filesystem::file_time_type time{};
        assets::SurfaceShaderSource source;
        bool parsed = false;
        std::string error;
        // Compilacion en un hilo (la primera vez): mientras, los materiales
        // usan el shader estandar; al terminar se rehacen (pollSurfaceShaders).
        struct Pending;
        std::shared_ptr<Pending> pending;
        // Compilado antes de que hubiera renderizador (el editor abre con la
        // escena ya cargada): el SPIR-V espera aqui y pollSurfaceShaders lo
        // instala en cuanto llega uno (antes se quedaba en "sin renderizador").
        bool awaiting_renderer = false;
        assets::SurfaceShaderPrograms deferred;
    };
    std::unordered_map<std::string, SurfaceShaderEntry> surface_shaders_;
    void compileSurfaceShader(const std::string& path, SurfaceShaderEntry& entry);
    // Instala los shaders compilados en segundo plano (hilo principal, cada frame).
    void pollSurfaceShaders();
    // Como surfaceShader, pero la primera vez compila en otro hilo y devuelve
    // -1 mientras (lo usan los materiales al construirse). surfaceShader (el
    // editor, MCP) sigue siendo sincrono: espera a la compilacion pendiente.
    std::int32_t surfaceShaderAsync(const std::string& path);
    // Shader y propiedades del .crmat en el material del renderizador; con
    // `texture`, tambien sus texturas (indice en el modelo).
    void applySurface(asset::MaterialData& data, const assets::MaterialAsset& material,
                      const std::function<std::int32_t(const std::string&)>* texture);
    // materialTextureSources: de un .crshader solo interesa que texturas pide, asi que
    // se lee y no se compila (nullopt = no se pudo leer). Nulo el resto del tiempo.
    std::unique_ptr<std::unordered_map<std::string, std::optional<assets::SurfaceShaderSource>>> listed_shaders_;
    bool loading_ = false;  // Options::loading de este sync
    std::unordered_map<std::string, bool> loading_files_;  // (cargando) archivos de textura que existen o no
    std::unordered_set<Uuid> live_materials_;     // solo factores

    Uuid loaded_environment_{};
    Uuid failed_environment_{};

    // Lightmaps: UUID de la entidad -> registro del horneado (se rehace al
    // cambiar la generacion del renderizador) y lo que se conto este frame.
    // Devuelve 0 (sin lightmap), 1 (con el suyo) o 3 (y ademas se movio desde el horneado).
    std::uint8_t assignLightmap(scene::Actor& actor, Entity e, const MeshRenderer& renderer_component,
                                const asset::ModelData& data, gfx::VulkanRenderer& renderer);
    std::unordered_map<Uuid, std::uint32_t> lightmap_index_;
    std::uint64_t lightmap_generation_ = ~0ull;
    std::uint64_t lightmap_frame_ = ~0ull;
    std::size_t stale_lightmaps_ = 0, stale_counting_ = 0;
    std::size_t lightmapped_actors_ = 0, lightmapped_counting_ = 0;

    // v31-hilos: el estado de animacion de cada entidad sin buscarlo en
    // animations_ (un mapa de miles de nodos) en cada frame: por indice de
    // entidad (entt::to_entity), el handle (con su version) y la direccion de
    // su nodo, estable hasta que se borra. Borrar uno quita su hueco
    // (forgetAnimationSlot); borrar muchos sube la epoca y valen todos de nuevo.
    struct AnimationSlot {
        entt::entity handle = entt::null;
        std::uint64_t epoch = 0;
        AnimationState* state = nullptr;
    };
    std::vector<AnimationSlot> animation_slots_;

    // --- v42: actores persistentes (render.PersistentActors) ---
    // Cada entidad conserva su hueco de scene.actors() mientras se dibuja, y
    // solo se rehacen los que cambian. Por indice de entidad: su hueco y con
    // que se relleno. Uno "asentado" (epoch == actor_epoch_) es un rigido en
    // reposo con su modelo resuelto: mientras su MeshRenderer (inputs) y su
    // Transform (version) sigan igual, su actor ya esta bien y no se toca.
    // Lo que sale deja su hueco al ultimo; lo que entra va al final o a un
    // hueco libre: un objeto que aparece no mueve a los demas.
    struct ActorRecord {
        entt::entity handle = entt::null;
        std::uint32_t slot = UINT32_MAX;
        std::uint64_t epoch = 0;    // 0 = sin asentar (se visita cada frame)
        std::uint64_t version = 0;  // Transform::version
        std::uint64_t inputs = 0;   // firma de lo que se lee de su MeshRenderer
        std::uint64_t seen = 0;     // ultimo frame_ en que se dibujo
    };
    std::vector<ActorRecord> actor_records_;  // por indice de entidad
    bool persistent_actors_ = false;          // el modo del ultimo sync
    std::uint64_t actor_epoch_ = 1;
    std::uint64_t actor_resolve_epoch_ = 0;   // resolve_epoch_, lightmaps y mundo de actor_epoch_
    std::uint64_t actor_lightmap_generation_ = 0;
    std::uint64_t actor_world_clears_ = 0;
    const World* actor_world_ = nullptr;
    std::uint64_t actor_revision_ = 0;        // scene::Actor::revision de lo que cambia en este sync
    // Los candidatos (Mesh Renderer, tela o cuerpo blando activos, en el orden
    // de activeOrder), mientras no cambie la estructura.
    std::vector<entt::entity> actor_candidates_;
    std::uint64_t actor_candidates_order_ = 0;
    std::size_t actor_candidates_pools_ = ~std::size_t{0};
    std::vector<std::uint8_t> actor_kind_;
    std::vector<std::uint32_t> actor_holes_;
    std::vector<entt::entity> actor_gone_;
    std::vector<std::uint8_t> actor_lightmap_;  // por hueco: 1 = con lightmap, 2 = movido desde el horneado
    std::size_t lightmapped_total_ = 0, stale_total_ = 0;
    ActorRecord& actorRecord(entt::entity handle);
    const ActorRecord* findActorRecord(entt::entity handle) const;
    bool actorSeenLately(entt::entity handle, const AnimationState& state) const;
    void dropActorSlots();
    bool beginPersistentActors(World& world, scene::Scene& scene, const gfx::VulkanRenderer& renderer);
    std::uint64_t animation_slot_epoch_ = 1;
    AnimationState& animationState(entt::entity handle);
    // v42: las entidades cuyo estado se creo en este sync (ver el olvido al final
    // de syncActors).
    std::vector<entt::entity> fresh_states_;
    void forgetAnimationSlot(entt::entity handle);
    // v31-hilos: la lista de candidatos de las ondas (ripple_candidates_) se
    // guarda mientras no cambie la estructura del mundo ni cuantos colliders
    // hay, y cuales caen lejos de la camara se mira en paralelo (ripple_near_).
    struct RippleListKey {
        const World* world = nullptr;
        std::uint64_t structure = 0;
        std::uint64_t scene = 0;
        std::size_t components = 0;
        bool operator==(const RippleListKey&) const = default;
    };
    RippleListKey ripple_list_key_{};
    bool ripple_list_valid_ = false;
    std::vector<std::uint8_t> ripple_near_;
};

}  // namespace cramion::ecs

#endif  // CRAMION_CORE_ECS_RENDER_SYNC_H
