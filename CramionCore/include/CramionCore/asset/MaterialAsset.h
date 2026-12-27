#ifndef CRAMION_CORE_ASSET_MATERIAL_ASSET_H
#define CRAMION_CORE_ASSET_MATERIAL_ASSET_H

// Material del proyecto (.crmat, JSON), como el Material de Unity: color,
// texturas sueltas de Assets (color, normal, metal, rugosidad, oclusion,
// emision), factores y tiling. Se asigna a los huecos de material de un
// MeshRenderer (arrastrandolo al objeto); los objetos con el mismo modelo y
// los mismos materiales se dibujan juntos (una llamada por material).

#include "CramionCore/Uuid.h"

#include <CramionFX/asset/Model.h>
#include <CramionFX/core/Math.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

namespace cramion::assets {

enum class MaterialMode : int {
    Opaque = 0,       // opaco (con recorte si el color tiene alfa: hojas, rejas)
    Transparent = 1,  // vidrio, agua: semitransparente
};

// Como se mezcla un material transparente (pasada forward, glass.frag).
enum class TransparentBlend : int {
    Glass = 0,     // vidrio: reflejo y transmision de una lamina (como siempre)
    Alpha = 1,     // iluminado y mezclado por su alfa (escudos, hologramas, cristales)
    Additive = 2,  // solo suma luz (fuego, magia, rayos)
};
const char* transparentBlendKey(TransparentBlend blend);  // "glass", "alpha", "additive"
TransparentBlend transparentBlendFromKey(const std::string& key);

enum class ReliefMode { Parallax, Tessellation };

// Modelo de material de Disney (Burley 2012/2015). Todos llevan el difuso de
// Burley y el especular GGX; cada uno anade su capa.
enum class ShadingModel { Standard, Clearcoat, Cloth, Subsurface, Anisotropic, Transmission, Hair };
inline constexpr int kShadingModelCount = 7;
const char* shadingModelKey(ShadingModel model);    // "standard", "clearcoat"...
ShadingModel shadingModelFromKey(const std::string& key);

struct MaterialAsset {
    Uuid uuid;
    MaterialMode mode = MaterialMode::Opaque;
    // Solo con mode = Transparent.
    TransparentBlend blend = TransparentBlend::Glass;
    // Sin luz (dominio Unlit): se ve el color tal cual mas su emision.
    bool unlit = false;
    // El color de vertice del modelo multiplica al color base.
    bool vertex_color = false;

    core::Vec4 base_color{1.0f, 1.0f, 1.0f, 1.0f};  // lineal; a = opacidad
    float metallic = 0.0f;
    float roughness = 0.5f;
    float reflectance = 0.04f;
    float normal_strength = 1.0f;
    bool normal_directx = false;  // normal map de Unreal/DirectX (+Y abajo)
    float occlusion_strength = 1.0f;
    core::Vec3 emissive{0.0f, 0.0f, 0.0f};
    float emissive_intensity = 1.0f;
    core::Vec2 tiling{1.0f, 1.0f};
    core::Vec2 offset{0.0f, 0.0f};
    // Relieve del mapa de alturas (parallax occlusion mapping) en metros:
    // lo que hay del negro al blanco del mapa (0.03 = 3 cm).
    float height_scale = 0.03f;
    float cavity_strength = 1.0f;  // cuanto oscurecen las grietas (mapa de cavidad)
    // Como se usa el mapa de alturas: parallax (la textura simula el relieve)
    // o teselacion (la malla se parte y sube de verdad: silueta y sombras).
    ReliefMode relief = ReliefMode::Parallax;
    float tessellation_density = 16.0f;  // teselacion maxima por borde (1..64)
    bool parallax_shadows = true;        // el relieve se sombrea a si mismo (sol)
    // Detalle de cerca: donde la textura se ve ampliada, nitidez, grano y
    // relieve mas finos que sus texeles (0 = nada, 1 = normal, hasta 1.875).
    float close_detail = 1.0f;

    // Modelo de Disney y sus parametros (0..1 salvo donde se indica).
    ShadingModel shading = ShadingModel::Standard;
    float specular_tint = 0.0f;          // la reflectancia toma el tono del color
    float clearcoat = 1.0f;              // barniz
    float clearcoat_roughness = 0.05f;
    float sheen = 1.0f;                  // tela
    float sheen_tint = 0.5f;
    float subsurface = 1.0f;             // subsurface
    float translucency = 0.5f;
    float subsurface_thickness = 0.05f;  // metros (0.01..0.3)
    float anisotropy = 0.8f;             // anisotropo
    float anisotropy_rotation = 0.0f;    // grados (0..180); pelo: direccion de la hebra
    float hair_shift = 0.6f;             // pelo: desplazamiento de los brillos a lo largo de la hebra (0..1)
    float hair_secondary = 0.5f;         // pelo: brillo secundario (del color del pelo)
    float ior = 1.5f;                    // transmision (vidrio): 1..2.5
    float transmission_thickness = 0.02f;  // metros (0..0.2)

    // Texturas: rutas dentro de Assets (vacias = solo el factor).
    std::string albedo;
    std::string normal;
    std::string metallic_map;   // gris: metalicidad (multiplica al factor)
    std::string roughness_map;  // gris: rugosidad
    std::string occlusion;
    std::string emissive_map;
    // Mapas de los packs de escaneos (Megascans, Poly Haven...):
    std::string height_map;    // gris: altura / displacement (blanco = alto) -> parallax
    std::string cavity_map;    // gris: grietas (negro = hueco): quita brillo y luz
    std::string specular_map;  // gris: reflectancia (0.5 = F0 0.04, como Unreal)
    std::string gloss_map;     // gris: brillo = 1 - rugosidad (si no hay rugosidad)
    std::string bump_map;      // gris: relieve fino; se usa como normal si no hay normal map

    // Shader de superficie propio (.crshader dentro de Assets; vacio = el
    // estandar) y los valores de sus propiedades por nombre (las que falten
    // usan el valor por defecto del shader). Las texturas son imagenes de Assets.
    std::string shader;
    std::map<std::string, core::Vec4> shader_values;
    std::map<std::string, std::string> shader_textures;
};

bool loadMaterial(const std::filesystem::path& path, MaterialAsset& out, std::string* error = nullptr);
// Sin UUID se le da uno nuevo (y se escribe en `material`).
bool saveMaterial(MaterialAsset& material, const std::filesystem::path& path, std::string* error = nullptr);

// Lo que obliga a volver a subir el modelo a la GPU si cambia (texturas,
// tiling, modo). Lo demas (colores y factores) se cambia en vivo.
std::uint64_t materialStructureHash(const MaterialAsset& material);

// Factores del material para el renderizador (sin las texturas).
asset::MaterialData toMaterialData(const MaterialAsset& material, const std::string& name);

// Material nuevo a partir de una imagen de color: busca junto a ella sus
// companeras por el sufijo del nombre (piedra_normal.png, piedra_rough.png,
// piedra_ao.png...), como los packs de texturas PBR. `image` y las rutas del
// resultado son relativas a `assets_root`.
MaterialAsset materialFromImage(const std::filesystem::path& assets_root, const std::string& image);

// Los mapas que acompanan a una imagen de color en su carpeta, por el nombre
// (piedra_albedo.png -> piedra_normal.png, Piedra-Rough.png, PiedraAO.png...;
// da igual '_', '-', ' ' o nada entre el nombre y el sufijo). Rutas absolutas;
// vacias las que no hay. Sirve tambien fuera de Assets.
struct CompanionMaps {
    std::filesystem::path normal;
    bool normal_directx = false;
    std::filesystem::path roughness, metallic, occlusion, emissive, height, cavity, specular, gloss, bump;
    // Empaquetados (se parten por canales al usarlos):
    std::filesystem::path metallic_smoothness;  // Unity estandar: R metal, A suavidad
    std::filesystem::path mask_map;             // Unity HDRP: R metal, G oclusion, A suavidad
    std::filesystem::path orm;                  // R oclusion, G rugosidad, B metal
};
CompanionMaps findCompanionMaps(const std::filesystem::path& color_image);

}  // namespace cramion::assets

#endif  // CRAMION_CORE_ASSET_MATERIAL_ASSET_H
