#ifndef CRAMION_ASSET_MODEL_H
#define CRAMION_ASSET_MODEL_H

#include "CramionFX/core/Math.h"
#include "CramionFX/core/SharedVector.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace cramion::asset {

// Influencias por vertice. Cuatro es el estandar (y lo que deja
// aiProcess_LimitBoneWeights): el numero de HUESOS del modelo no tiene limite,
// solo cuantos afectan a cada vertice.
inline constexpr std::uint32_t kMaxBoneInfluences = 4;

// Propiedades de numeros (vec4) de un shader de superficie (.crshader): el
// tope de assets::kMaxShaderValues y el paso de CRAMION_PARAM en
// surface_common.glsl (los tres deben coincidir).
inline constexpr std::size_t kSurfaceParamCount = 16;

// Vertice de un modelo con esqueleto. 80 bytes, dato puro: la descripcion para
// Vulkan vive en gfx::SkinnedPass.
struct SkinnedVertex {
    core::Vec3 position;
    core::Vec3 normal;
    core::Vec2 uv;
    // Tangente para el normal map: xyz = direccion de +U en la superficie,
    // w = +-1 segun la orientacion de la bitangente (UV reflejadas).
    core::Vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
    // Indices en ModelData::bones. Son uint32, asi que tampoco limitan el
    // numero de huesos.
    std::uint32_t joints[kMaxBoneInfluences] = {0, 0, 0, 0};
    float weights[kMaxBoneInfluences] = {0.0f, 0.0f, 0.0f, 0.0f};
};

// Formato de los pixeles de una textura ya decodificada. Los BC ("block
// compression", DXT) se suben comprimidos a la GPU tal cual vienen del DDS.
enum class TextureFormat : std::uint8_t {
    Rgba8,  // 4 bytes por pixel; los mips los genera la GPU
    Bc1,    // DXT1: color (+ alfa de 1 bit), 8 bytes por bloque de 4x4
    Bc2,    // DXT3: color + alfa explicito
    Bc3,    // DXT5: color + alfa interpolado
    Bc4,    // un canal
    Bc5,    // dos canales (normal maps: X e Y)
    Bc7,    // color de alta calidad
    // Los de movil (MobileTextures.h): solo en memoria, nunca en un .crdata.
    // Los dos en bloques de 4x4 de 16 bytes, como BC7.
    Astc4x4,   // ASTC LDR 4x4
    Etc2Rgba8, // ETC2 RGB + alfa EAC
};

// Bytes por bloque de 4x4 de un formato BC, ASTC 4x4 o ETC2 (0 para Rgba8).
std::uint32_t blockBytes(TextureFormat format);
// Bytes de un nivel de mip de `width` x `height`.
std::size_t mipByteSize(TextureFormat format, std::uint32_t width, std::uint32_t height);

// Para que sirve una textura: elige su formato al comprimirla (como Unity y
// Unreal). Color (albedo, emisivo) y datos (metal, rugosidad, oclusion)
// opacos van a BC1 (4 bits por pixel); los normal maps, lo que tiene alfa,
// los datos finos (la altura del parallax) y lo que no se sabe, a BC7 (8).
// Ui: imagenes de la interfaz (ImGui): BC7 y mips sin pasar a lineal, como
// los hacia la GPU con un blit sobre RGBA8 UNORM.
enum class TextureUsage : std::uint8_t { Unknown, Color, Normal, Data, PreciseData, Ui };

// Imagen del modelo. Mientras se carga guarda el archivo tal cual (`encoded`,
// PNG/JPG/TGA/DDS) o solo su ruta (`source_path`); al final todas se leen y
// decodifican en paralelo y `encoded` queda vacio.
struct TextureData {
    std::string name;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    TextureFormat format = TextureFormat::Rgba8;
    // Niveles guardados en `pixels`, seguidos (solo los BC traen mas de uno).
    std::uint32_t mip_levels = 1;
    std::vector<std::uint8_t> pixels;
    std::vector<std::uint8_t> encoded;
    // Archivo del que se lee si `encoded` esta vacio. La cache del modelo
    // guarda solo la ruta: no duplica gigas de texturas que ya estan en disco.
    std::string source_path;
    // Mapa de alturas en escala de grises (el "bump" de los OBJ): al
    // decodificarlo se convierte en un normal map en espacio tangente.
    bool height_map = false;
    // Si tiene recortes por alfa (texeles por debajo de la mitad): -1 sin
    // saber (se mira en los pixeles), 0 no, 1 si. Lo pone la compresion BC7,
    // que no se puede mirar sin descomprimir.
    std::int8_t alpha = -1;
    // Para que la usan los materiales (assignTextureUsage).
    TextureUsage usage = TextureUsage::Unknown;
};

// Material PBR metal/rugosidad (el de glTF 2.0 y Unreal).
struct MaterialData {
    std::string name;
    core::Vec4 base_color{1.0f, 1.0f, 1.0f, 1.0f};
    core::Vec3 emissive{0.0f, 0.0f, 0.0f};
    float metallic = 0.0f;
    float roughness = 0.8f;
    float occlusion_strength = 1.0f;
    float normal_scale = 1.0f;
    // Reflectancia a incidencia normal (F0) si no es metal: 0.04 es la de
    // casi todos los dielectricos (piedra, madera, plastico). Mas alta, la
    // superficie refleja mas tambien vista de frente (marmol pulido, laca).
    float reflectance = 0.04f;
    // Convenio del normal map: OpenGL (+Y arriba en la imagen, el de glTF) o
    // DirectX (+Y abajo: Unreal, Lumberyard/Bistro). El archivo no lo dice.
    bool normal_map_directx = false;
    // Parallax occlusion mapping: altura en el canal G de occlusion_texture
    // (R = oclusion); 0 = sin relieve. En metros.
    float height_scale = 0.0f;
    // El relieve sube los vertices de verdad (teselacion) en vez del parallax:
    // silueta y sombras reales. Si la GPU no tesela, parallax.
    bool tessellation = false;
    // Teselacion maxima (cada triangulo se parte hasta en N por borde, 1..64).
    float tessellation_density = 16.0f;
    // Auto-sombra del parallax hacia el sol (las piedras se sombrean entre si).
    bool parallax_shadows = true;
    // Detalle de cerca (close_detail.glsl): nitidez, grano y relieve finos
    // donde la textura se queda sin texeles. 0 = nada, 1 = normal, hasta 1.875.
    float close_detail = 1.0f;

    // Modelo de material de Disney (disney_brdf.glsl): 0 estandar, 1 barniz,
    // 2 tela, 3 subsurface, 4 anisotropo, 5 transmision (solo transparentes).
    // Todos llevan el difuso de Burley; cada uno usa sus parametros (0..1
    // salvo donde se indica).
    int shading_model = 0;
    float specular_tint = 0.0f;         // la reflectancia toma el tono del color
    float clearcoat = 1.0f;             // barniz: cuanto
    float clearcoat_roughness = 0.05f;  // barniz: rugosidad
    float sheen = 1.0f;                 // tela: brillo de los bordes
    float sheen_tint = 0.5f;            // tela: tono del color en el sheen
    float subsurface = 1.0f;            // subsurface: difuso aplanado (Hanrahan-Krueger)
    float translucency = 0.5f;          // subsurface: luz que atraviesa
    float subsurface_thickness = 0.05f; // subsurface: grosor en metros (0.01..0.3)
    float anisotropy = 0.8f;            // anisotropo: cuanto se estira el brillo
    float anisotropy_rotation = 0.0f;   // anisotropo: grados (0..180) sobre la tangente
    float hair_shift = 0.6f;            // pelo: desplazamiento de los brillos (0..1)
    float hair_secondary = 0.5f;        // pelo: brillo secundario (0..1)
    float ior = 1.5f;                   // transmision: indice de refraccion (1..2.5)
    float transmission_thickness = 0.02f;  // transmision: grosor en metros (0..0.2)
    // R de metallic_roughness_texture = reflectancia (0.5 -> F0 0.04). El
    // alfa de esa textura es siempre la cavidad (1 = sin grietas).
    bool specular_map = false;
    // Vidrio, agua: materiales semitransparentes sin textura con alfa. Un
    // renderizador diferido no puede mezclarlos: van en la pasada forward del
    // vidrio (glass.frag), despues de la iluminacion.
    bool transparent = false;
    // Como se mezcla lo transparente (glass.frag): 0 vidrio (reflejo y
    // transmision de una lamina), 1 alfa (iluminado, premultiplicado: escudos,
    // hologramas, cristales de mana), 2 aditivo (solo suma luz). La emision
    // se suma en los tres y entra en el bloom.
    std::uint8_t transparent_blend = 0;
    // Sin luz (dominio Unlit): se ve el color del material tal cual, mas su
    // emision (opaco: modelo 8 del G-buffer; transparente: glass.frag).
    bool unlit = false;
    // El color de vertice del modelo (ModelData::vertex_colors) multiplica al
    // color base. Sin el, los shaders lo pueden leer igual (VERTEX_COLOR).
    bool vertex_color_albedo = false;

    // Indices en ModelData::textures; -1 = sin textura (solo los factores).
    std::int32_t albedo_texture = -1;
    // glTF: B = metalicidad, G = rugosidad (R libre u oclusion).
    std::int32_t metallic_roughness_texture = -1;
    std::int32_t normal_texture = -1;
    std::int32_t occlusion_texture = -1;
    std::int32_t emissive_texture = -1;

    // Shader de superficie del usuario (.crshader), ya registrado en el
    // renderizador (VulkanRenderer::createSurfaceShader); -1 = el estandar. Sus
    // propiedades (kSurfaceParamCount vec4) y hasta 4 texturas propias (indices en
    // ModelData::textures; -1 = blanca). No se guardan en la cache del modelo:
    // los pone RenderSync al aplicar un .crmat.
    std::int32_t surface_shader = -1;
    std::array<core::Vec4, kSurfaceParamCount> surface_params{};
    std::array<std::int32_t, 4> surface_textures{-1, -1, -1, -1};

    // Render Textures (lo que ve una camara con Target Texture): id del
    // renderizador (VulkanRenderer::createRenderTexture) en el color o en la
    // emision; -1 = la textura normal. Los pone RenderSync.
    std::int32_t albedo_render_texture = -1;
    std::int32_t emissive_render_texture = -1;

    // Tiling del .crmat: la UV de todas sus texturas es uv * uv_scale +
    // uv_offset. Lo aplican los shaders (set 1 del material; rayos: su
    // material), no los vertices: una variante que solo cambia el tiling
    // comparte la malla con su original. Lo pone RenderSync; no se guarda en
    // la cache del modelo.
    core::Vec2 uv_scale{1.0f, 1.0f};
    core::Vec2 uv_offset{0.0f, 0.0f};
};

// Tramo del buffer de indices que se dibuja con un material. Los escenarios
// se parten ademas en celdas del espacio (ver ObjLoader), asi que un mismo
// material puede tener varias submallas: cada una con su caja, para
// descartar las que quedan fuera de camara o de una sombra.
struct SubMesh {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::uint32_t material = 0;
    // Caja envolvente en el espacio del modelo (pose de reposo).
    core::Vec3 bounds_min{0.0f, 0.0f, 0.0f};
    core::Vec3 bounds_max{0.0f, 0.0f, 0.0f};
    // De que parte del archivo viene: el nodo (ModelData::nodes) con assimp,
    // o el objeto/grupo ("o"/"g") con los OBJ importados por objetos. -1 =
    // sin dato. El importador de assets de CramionCore la usa para partir el
    // modelo en piezas, como Unity (un hijo por malla).
    std::int32_t node = -1;
};


// Nodo de la jerarquia del modelo. Se guarda la jerarquia entera, no solo los
// huesos: los nodos intermedios tambien pueden estar animados o llevar una
// transformacion (la escala de cm a m de un FBX, por ejemplo).
//
// Los nodos estan ordenados de forma que un padre siempre va antes que sus
// hijos, asi la pose global se calcula en una sola pasada.
struct Node {
    std::string name;
    std::int32_t parent = -1;
    core::Mat4 local = core::Mat4::identity();  // Transformacion en reposo.
};

// Hueso: un nodo que deforma vertices. `offset` (la "inverse bind matrix")
// lleva un vertice del espacio de la malla al espacio del hueso en reposo.
struct Bone {
    std::string name;
    std::int32_t node = -1;
    core::Mat4 offset = core::Mat4::identity();
};

struct VectorKey {
    float time = 0.0f;  // Segundos.
    core::Vec3 value;
};

struct QuatKey {
    float time = 0.0f;  // Segundos.
    core::Quat value;
};

// Pista de animacion de un nodo. Si alguna lista esta vacia, esa componente
// se toma de la pose de reposo.
struct AnimationChannel {
    std::int32_t node = -1;
    std::vector<VectorKey> positions;
    std::vector<QuatKey> rotations;
    std::vector<VectorKey> scales;
};

// Evento (notify) en un instante de un clip: el fotograma del golpe, un paso,
// el punto de lanzamiento de un hechizo. Llega a los scripts como el mensaje
// OnAnimationEvent {name, clip, params, time}. `params`: texto libre (o JSON).
struct ClipEvent {
    std::string name;
    float time = 0.0f;  // Segundos.
    std::string params;
};

struct CurveKey {
    float time = 0.0f;
    float value = 0.0f;
};

// Curva float de un clip (lineal entre claves; fuera, la clave del extremo):
// la leen los scripts con entity().animatorCurve("nombre").
struct ClipCurve {
    std::string name;
    std::vector<CurveKey> keys;  // ordenadas por tiempo
    float sample(float time) const;
};

// Seccion de un clip para los montages: desde `time` hasta la siguiente. Al
// terminar salta a `next` (vacio = sigue con la siguiente; su propio nombre =
// bucle).
struct ClipSection {
    std::string name;
    float time = 0.0f;
    std::string next;
};

// Clave de peso de una forma de mezcla (0..1; puede pasar de 1).
struct BlendShapeKey {
    float time = 0.0f;  // Segundos.
    float weight = 0.0f;
};

// Pista que anima el peso de una forma (ModelData::blend_shapes[shape]).
struct BlendShapeTrack {
    std::uint32_t shape = 0;
    std::vector<BlendShapeKey> keys;
};

struct AnimationClip {
    std::string name;
    float duration = 0.0f;  // Segundos.
    std::vector<AnimationChannel> channels;
    // Metadatos de juego (ver ecs::ClipMeta en AnimatorController.h): NO van
    // en la cache ni en el .crdata; se leen de la cabecera del .cranim o del
    // archivo lateral <modelo>.crclipmeta.
    std::vector<ClipEvent> events;      // ordenados por tiempo
    std::vector<ClipCurve> curves;
    std::vector<ClipSection> sections;  // ordenadas por tiempo
    // Pesos de formas de mezcla animados por la toma (curvas DeformPercent
    // del FBX, pesos de morph de glTF). Vacio casi siempre.
    std::vector<BlendShapeTrack> blend_tracks;
};

// Forma de mezcla (morph target / blend shape): desplazamientos dispersos
// de los vertices del modelo con peso 1. La posicion final es
// base + sum(peso * delta). Las de varias mallas con el mismo nombre (la
// cara y las pestanas con "Blink") son una sola forma.
// Forma intermedia (in-between de FBX): otro destino del mismo canal con su
// peso de canal (0 < weight < 1). Entre dos destinos consecutivos (la base
// en 0, las intermedias y la forma en 1) el canal interpola lineal; las
// deltas son absolutas respecto a la base, como las de la forma.
struct BlendShapeInBetween {
    float weight = 0.5f;
    std::vector<std::uint32_t> vertices;
    std::vector<core::Vec3> position_deltas;
    std::vector<core::Vec3> normal_deltas;
};

struct BlendShape {
    std::string name;
    float default_weight = 0.0f;              // el del archivo (0..1)
    std::vector<std::uint32_t> vertices;      // indices en ModelData::vertices, crecientes
    std::vector<core::Vec3> position_deltas;  // uno por vertice de la lista
    std::vector<core::Vec3> normal_deltas;    // vacio, o uno por vertice de la lista
    // Intermedias, ordenadas por peso (vacio casi siempre). Van en el .crdata
    // como extension al final del bloque BSHP: los lectores de antes la saltan.
    std::vector<BlendShapeInBetween> in_betweens;
};

// Nivel de detalle simplificado (LOD1, LOD2...) de un modelo estatico. Usa los
// mismos vertices; sus submallas (clusteres por material, con su caja) apuntan
// a ModelData::lod_indices. `error`: cuanto se desvia como mucho de la malla
// original, en unidades del modelo; el renderizador lo pasa a pixeles para
// elegir el nivel.
struct MeshLod {
    std::vector<SubMesh> submeshes;
    float error = 0.0f;
};

// Modelo completo en CPU, listo para subir a la GPU y animar.
struct ModelData {
    std::string name;

    // Geometria con copia al escribir (core::SharedVector): las copias del
    // modelo (variantes de material) la comparten hasta que una la cambia.
    core::SharedVector<SkinnedVertex> vertices;
    core::SharedVector<std::uint32_t> indices;
    std::vector<SubMesh> submeshes;
    // Cuantos de `vertices` son de LOD0. Los niveles de detalle que llevan los
    // suyos (a mano, o rehechos con cubos mas grandes) los ponen detras: quien
    // recorra todos los vertices (colisiones, lotes) tiene que parar aqui. 0 =
    // todos.
    std::uint32_t lod0_vertices = 0;
    std::size_t lod0VertexCount() const {
        return lod0_vertices != 0 ? std::min<std::size_t>(lod0_vertices, vertices.size()) : vertices.size();
    }
    // Color de vertice (COLOR_0 del archivo), RGBA8 tal cual viene (r en los
    // 8 bits bajos). Vacio = el modelo no lo trae; si no, uno por vertice.
    // Aparte de SkinnedVertex para no engordar los 80 bytes de todos: la GPU
    // lo lee por gl_VertexIndex (set 1, binding 11) solo en los que lo tienen.
    // Se guarda en la cache y en el .crdata (al final de la pieza).
    core::SharedVector<std::uint32_t> vertex_colors;

    std::vector<MaterialData> materials;
    std::vector<TextureData> textures;

    std::vector<Node> nodes;
    std::vector<Bone> bones;
    std::vector<AnimationClip> animations;

    // LODs automaticos (generateLods): se crean al cargar, no se guardan en
    // la cache ni en el .crdata. LOD0 son `indices`/`submeshes`.
    core::SharedVector<std::uint32_t> lod_indices;
    std::vector<MeshLod> lods;
    // Los de ahora son los rapidos: los buenos se estan haciendo (LodCache.h,
    // setLodsInBackground).
    bool provisional_lods = false;
    // false: el detalle lo decide quien hizo el modelo (LODs a mano, o el ajuste
    // Off / Manual de la importacion). Ni LODs automaticos ni geometria virtualizada
    // (ClusterHierarchy.h). Tampoco se guarda.
    bool automatic_detail = true;

    // UV de lightmap (UV2) por vertice, en [0, 1]: las pone la iluminacion
    // horneada al cargar (CramionCore lighting::applyLightmapUvs). Vacio = sin
    // lightmap; (-1, -1) = ese vertice no lo tiene (pieza diminuta: sondas).
    // Como los LODs, no se guardan en la cache ni en el .crdata.
    std::vector<core::Vec2> lightmap_uvs;
    // Huella de la disposicion aplicada (LightmapUvLayout::layout_hash; 0 =
    // ninguna): RenderSync solo usa un registro del lightmap si coincide. Solo
    // en memoria: no se guarda nunca.
    std::uint64_t lightmap_layout_hash = 0;

    // Formas de mezcla (morph targets). Vacio = ninguna. Se guardan en la
    // cache y en el .crdata (bloque "BSHP" versionado al final de la pieza;
    // los lectores antiguos lo ignoran). Solo las importa la lectura con
    // esqueleto (personajes), no la partida en piezas.
    std::vector<BlendShape> blend_shapes;
};

// Aplica formas de mezcla en la CPU (la referencia de la de la GPU y de las
// pruebas): `weights[i]` es el peso de blend_shapes[i] (los que falten, 0).
// Devuelve los vertices del modelo con las posiciones y normales movidas
// (las normales, renormalizadas).
std::vector<SkinnedVertex> applyBlendShapes(const ModelData& model, const std::vector<float>& weights);

// Peso de una pista de forma en `time` (segundos), interpolando lineal entre
// claves; antes de la primera y despues de la ultima, la de ese extremo.
float sampleBlendShapeTrack(const BlendShapeTrack& track, float time);

// Indice de la forma `name` en el modelo, o -1.
std::int32_t findBlendShape(const ModelData& model, const std::string& name);

// --- Formas en la GPU (morph.comp) ---
// Cada forma es uno o varios "destinos": el suyo (peso 1) y sus intermedias,
// en ese orden. blendShapeTargetCount = destinos del modelo.
std::uint32_t blendShapeTargetCount(const ModelData& model);
// Peso de cada destino a partir de los pesos de las formas (`count` de
// `weights`; los que falten, 0). Sin intermedias, el mismo peso. Devuelve si
// alguno es distinto de 0.
bool blendShapeTargetWeights(const ModelData& model, const float* weights, std::size_t count,
                             std::vector<float>& targets);
// Las formas por vertice (lo que lee morph.comp): `offsets` (vertices + 1)
// da el tramo de cada vertice en `entries`, 8 floats por entrada: delta de la
// posicion y el destino (bits de un uint en el 4.o), delta de la normal y 0.
// `touches_normals`: por vertice, 1 si alguna entrada mueve la normal.
struct PackedBlendShapes {
    std::vector<std::uint32_t> offsets;
    std::vector<float> entries;
    std::vector<float> reach;  // por destino: la delta mayor (lo que mas mueve un vertice a peso 1)
    std::uint32_t targets = 0;
    bool empty() const { return entries.empty(); }
};
PackedBlendShapes packBlendShapes(const ModelData& model);
// Cuanto puede salirse un vertice de la malla base con esos pesos de destino:
// la suma de lo que mueve cada uno (PackedBlendShapes::reach) por su peso. Los
// que estan a 0 no cuentan: un modelo con muchas formas y pocas puestas a la
// vez no crece por las que no usa.
float blendShapeReach(const std::vector<float>& reach, const std::vector<float>& target_weights);
// Referencia en la CPU de morph.comp (pruebas y el modo compatible): los
// vertices con los pesos de destino aplicados (normales renormalizadas donde
// alguna delta las mueve). `out` debe tener el tamano del modelo.
void applyPackedBlendShapes(const ModelData& model, const PackedBlendShapes& packed, const float* target_weights,
                            SkinnedVertex* out);

// --- Cargador de FBX (CVar asset.fbx.Loader en CramionCore) ---
// Assimp es el de siempre; Ufbx el nuevo (ufbx 0.23.1). Solo cambia como se
// leen los .fbx: glTF y DAE siguen con assimp y OBJ con el lector propio.
enum class FbxLoader : std::uint8_t { Assimp, Ufbx };
void setFbxLoader(FbxLoader loader);
FbxLoader fbxLoader();
// Si la importacion guarda las formas de mezcla (CVar
// asset.import.BlendShapes). Con false, como antes.
void setImportBlendShapes(bool enabled);
bool importBlendShapes();
// Mallas con formas sin esqueleto ni nodos animados (una cara suelta, un
// objeto con morphs): con true se importan como pieza animada para conservar
// sus formas y sus pistas de peso (CVar asset.import.BlendShapeMeshes; por
// defecto false: como antes, horneadas o partidas en piezas y sin formas).
void setImportBlendShapeMeshes(bool enabled);
bool importBlendShapeMeshes();

// Lo que hace sourceIsAnimated en el importador de CramionCore (tomas, o
// piel con 2 huesos distintos) leido con ufbx: -1 si no aplica (no es FBX o
// el cargador es assimp), 0 no, 1 si.
int ufbxSourceIsAnimated(const std::filesystem::path& path);

// Genera los LODs de un modelo estatico (sin animaciones, un hueso) con
// meshoptimizer: cada nivel con ~la mitad de triangulos que el anterior,
// quitando las piezas sueltas que ya no se ven (hojas, briznas). No hace nada
// con modelos animados o de pocos triangulos. Devuelve los niveles creados.
std::size_t generateLods(ModelData& model);

// LODs hechos a mano (las mallas _LOD1.._LODn del archivo, ya en el espacio
// de `model`): sustituye los automaticos. Sus vertices se anaden detras de
// los de LOD0 (con color de vertice y UV de lightmap de relleno si `model`
// los tiene) y sus materiales se emparejan con los de LOD0 por nombre. Los
// niveles van en orden; uno con mas triangulos que el anterior se salta. El
// error de cada nivel se estima por cuanto reduce los triangulos. Devuelve
// los niveles creados (0 con piezas con esqueleto).
std::size_t setManualLods(ModelData& model, const std::vector<const ModelData*>& levels);

// Ordena los triangulos de cada submalla para que la GPU reutilice los
// vertices ya transformados (meshopt_optimizeVertexCache): mismos triangulos
// y en la misma submalla, solo en otro orden. Las de materiales transparentes
// no se tocan (el orden cambia la mezcla). Devuelve los vertices transformados
// por triangulo (ACMR, modelo de cache de 16) antes y despues.
struct VertexCacheStats {
    float acmr_before = 0.0f;
    float acmr_after = 0.0f;
};
VertexCacheStats optimizeVertexCache(std::vector<std::uint32_t>& indices, const std::vector<SubMesh>& submeshes,
                                     const std::vector<MaterialData>& materials, std::size_t vertex_count);
// La de LOD0 (model.indices); generateLods la aplica tambien a cada nivel.
VertexCacheStats optimizeVertexCache(ModelData& model);

// Parte en clusteres unas submallas cualesquiera (como clusterSubmeshes) y
// calcula sus cajas. Para los LODs, que tienen sus propios indices.
void clusterIndexRanges(const std::vector<SkinnedVertex>& vertices, std::vector<std::uint32_t>& indices,
                        std::vector<SubMesh>& submeshes);

// Carga un modelo (FBX y cualquier formato que tenga assimp activado) con su
// esqueleto, sus animaciones y sus texturas, incrustadas o en archivos junto
// al modelo. Lanza std::runtime_error si no se puede leer.
//
// `force_static`: para escenarios. Hornea la jerarquia en los vertices aunque
// el archivo traiga animaciones (se descartan), para que el frustum culling
// trabaje por trozos. Sin el, solo se hornea si nada se anima.
ModelData loadModel(const std::filesystem::path& path, bool force_static = false);

// Metros por unidad segun el propio archivo (FBX: UnitScaleFactor / 100;
// Mixamo, Maya y 3ds Max suelen ir en centimetros = 0.01). 1 si no lo dice
// (glTF ya va en metros; OBJ no tiene unidades). Es el "Convert Units" de
// Unity: el importador lo multiplica por su Scale Factor.
float fileUnitScale(const std::filesystem::path& path);

// Escala uniforme horneada en todo el modelo: vertices, nodos, huesos
// (bind pose), pistas de posicion de las animaciones y cajas. Con ella el
// modelo mide lo mismo lo use quien lo use (no depende de la raiz).
void scaleModel(ModelData& model, float scale);

// Solo las animaciones de un archivo (p. ej. los FBX de animaciones de Mixamo,
// sin malla), con sus pistas asignadas por nombre de nodo a `target` (el
// esqueleto del personaje que las va a usar). Las pistas de nodos que no
// existan en `target` se descartan. Vacio (y `error`) si no se puede leer.
// `scale` multiplica sus posiciones (el Scale Factor del personaje; con
// `convert_units` tambien la unidad del archivo, como al importar el modelo).
std::vector<AnimationClip> loadAnimationClips(const std::filesystem::path& path, const std::vector<Node>& target,
                                              std::string* error = nullptr, float scale = 1.0f,
                                              bool convert_units = true);

// Calcula la caja de cada submalla a partir de sus vertices (pose de reposo).
void computeSubmeshBounds(ModelData& model);

// --- Por pasos (el importador de assets de CramionCore) ---
// loadModel() = importModelSource() + cache + finalizeModel().

// Lee el archivo original (OBJ con el lector propio, el resto con assimp) sin
// usar ni escribir la cache y SIN decodificar las texturas: quedan tal como
// vienen (`encoded`) o solo con su ruta (`source_path`).
// Avance de la lectura (0..1), llamado desde el hilo que importa. Con OBJ
// no se llama (el lector propio no informa).
using ImportProgressCallback = std::function<void(float)>;

ModelData importModelSource(const std::filesystem::path& path, bool force_static = false,
                            const ImportProgressCallback& on_progress = {});

// Como importModelSource(), pero conservando la jerarquia para partir el
// modelo en piezas: sin hornear los nodos (cada malla queda en el espacio de
// SU nodo, SubMesh::node indica cual), sin animaciones y sin clusteres. En
// los OBJ, SubMesh::node es el indice del objeto/grupo y `nodes` trae uno por
// objeto (transform identidad).
ModelData importModelHierarchy(const std::filesystem::path& path,
                               const ImportProgressCallback& on_progress = {});

// Junta las submallas del mismo material y nodo y las parte en clusteres
// para el culling (rejilla relativa a su caja, con un minimo de triangulos
// por cluster: no depende de la unidad del archivo), y recalcula las cajas.
void clusterSubmeshes(ModelData& model);

// true si un modelo estatico tiene muchas mas submallas de las que daria
// clusterSubmeshes() (p. ej. un .crdata importado en centimetros con las
// celdas fijas de 5 unidades de versiones anteriores): conviene reagrupar.
bool isOverClustered(const ModelData& model);

// Lee a `encoded` las texturas que solo tenian ruta y la borra: el modelo
// queda autonomo (no depende de archivos sueltos). Devuelve cuantas no se
// encontraron.
std::uint32_t embedTextures(ModelData& model);

// Lado maximo de las texturas de los modelos al decodificarlas (0 = sin
// limite). Las mayores se reducen a la mitad las veces necesarias (media de
// 2x2), y las comprimidas (DDS) pierden sus mips mas grandes: ocupan menos RAM
// y VRAM. Lo pone el renderizador segun el perfil de hardware (calidad de
// texturas); afecta a lo que se carga despues.
void setMaxTextureSize(std::uint32_t size);
std::uint32_t maxTextureSize();

// Las texturas BC de los DDS se descomprimen a RGBA8 al cargarlas (en
// paralelo, despues de quitarles los mips que sobran): lo pide el
// renderizador si la GPU no las lee (casi todas las de movil).
void setDecodeBlockCompressed(bool decode);

// Decodifica todas las texturas (en paralelo) y comprueba que haya
// triangulos. Lanza std::runtime_error si el modelo esta vacio. `label` es
// para los mensajes.
void finalizeModel(ModelData& model, const std::string& label);
// Marca cada textura con su uso segun los huecos de material que la usan
// (TextureData::usage). La misma textura en dos papeles distintos queda en
// el mas exigente (normal map o datos finos: BC7).
void assignTextureUsage(ModelData& model);

// Texturas "perezosas": sin pixeles ni bytes, solo `source_path` (un archivo
// o algo que entiende el resolvedor). No ocupan RAM: se decodifican al
// subirlas a la GPU (en el hilo de la subida) y se tiran. Las usan las
// variantes de material: 94 objetos con materiales propios eran 30 GB de
// copias decodificadas de las mismas texturas.
bool isLazyTexture(const TextureData& texture);
// `source` -> textura ya decodificada (RGBA8). false si no es suya.
using TextureResolver = std::function<bool(const std::string& source, TextureData& out)>;
void setTextureResolver(TextureResolver resolver);
// Clave de cache de una receta sin hacerla (de las fechas de sus archivos):
// 0 si no es suya. Con ella la textura comprimida sale de la cache.
// `portable_root` no vacia: la clave portable (rutas dentro de esa carpeta,
// sin fechas; la del juego exportado) en vez de la de rutas y fechas.
using TextureKeyResolver =
    std::function<std::uint64_t(const std::string& source, const std::filesystem::path& portable_root)>;
void setTextureKeyResolver(TextureKeyResolver resolver);
std::uint64_t resolveTextureKey(const std::string& source, const std::filesystem::path& portable_root = {});
// Pedir una textura sin sus `skip` mips mas grandes (el streaming entra con menos
// detalle). Si esta comprimida en la cache ni se leen del disco: con dos menos, un
// dieciseisavo del archivo. `skipped`: los que ya no trae (0 con las demas texturas, que
// van enteras: los quita quien la sube) y, entonces, sus medidas enteras.
struct TextureTail {
    int skip = 0;
    int skipped = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};
// Decodifica una textura perezosa en `out` (con el tamano maximo). Se puede
// llamar desde cualquier hilo.
bool resolveLazyTexture(const TextureData& lazy, TextureData& out, TextureTail* tail = nullptr);

}  // namespace cramion::asset

#endif  // CRAMION_ASSET_MODEL_H
