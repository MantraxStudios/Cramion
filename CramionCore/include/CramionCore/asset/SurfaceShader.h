#ifndef CRAMION_CORE_ASSET_SURFACE_SHADER_H
#define CRAMION_CORE_ASSET_SURFACE_SHADER_H

// Shaders de superficie del usuario (.crshader), como los "surface shaders"
// de Unity: GLSL que cambia la superficie (color, normal, brillo, emision...)
// y opcionalmente mueve los vertices; el motor lo mete en su shader del
// G-buffer (CramionFX/shaders/surface.vert/.frag), asi recibe la luz, las
// sombras, los reflejos y la lluvia como cualquier material.
//
//   // Holograma
//   property color tinte = 0.2, 0.8, 1.0
//   property range velocidad = 2.0 (0, 10)
//   property texture ruido
//
//   void surface(inout Surface s) {
//       float bandas = sin(s.worldPosition.y * 40.0 - TIME * velocidad);
//       s.emission = tinte * (0.5 + 0.5 * bandas);
//   }
//
//   void vertex(inout Vertex v) { ... }   // opcional
//
//   domain transparent   // opcional: forward, sobre la imagen ya iluminada
//
// vertex() tambien mueve la sombra (surface_shadow.vert) y se evalua otra vez
// con la pose y el tiempo del frame anterior (TIME - DELTA_TIME) para los
// vectores de movimiento. Con `domain transparent` el material se dibuja en
// la pasada del vidrio (surface_forward.frag, sin luz: albedo * alpha +
// emision, premultiplicado) y puede leer sceneColor(uv), sceneDepth(uv),
// sceneLinearDepth(uv), sceneWorldPosition(uv), sceneEmission(uv),
// depthFade(s, m) y SCREEN_UV: distorsion de calor, ondas de choque,
// refraccion, escudos. Librerias en los dos stages: noise/fbm (las de
// siempre), gradientNoise(D), simplexNoise, fbmNoise, ridgedNoise, voronoi,
// curlNoise, random, pcgHash (surface_common.glsl).
//
// Propiedades: float, range (min, max), color, vector (hasta 16 en total) y
// texture (hasta 4). Se leen por su nombre en el codigo y se editan en el
// material (.crmat) que usa el shader.

#include <CramionFX/core/Math.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cramion::assets {

inline constexpr const char* kSurfaceShaderExtension = ".crshader";
inline constexpr int kMaxShaderValues = 16;   // float, range, color, vector (= gfx::kSurfaceParamCount)
inline constexpr int kMaxShaderTextures = 4;  // texture

enum class ShaderPropertyType { Float, Range, Color, Vector, Texture };

// Donde se dibuja: el G-buffer (lo de siempre, recibe toda la luz) o la
// pasada forward de lo transparente (lee el color y la profundidad de la
// escena). Los dos pueden ir sin luz (SurfaceShaderSource::unlit).
enum class SurfaceDomain { Opaque, Transparent };

// Que plantilla monta generateSurfaceGlsl.
enum class SurfaceStage {
    Vertex,        // surface.vert
    Fragment,      // surface.frag (opaco) o surface_forward.frag (transparente)
    ShadowVertex,  // surface_shadow.vert (solo con vertex())
};

struct ShaderProperty {
    std::string name;
    ShaderPropertyType type = ShaderPropertyType::Float;
    core::Vec4 value{0.0f, 0.0f, 0.0f, 0.0f};  // por defecto
    float min = 0.0f;                           // range
    float max = 1.0f;
    int slot = 0;  // vec4 de las propiedades o textura (0..3)
    int line = 0;
};

struct SurfaceShaderSource {
    std::string name;  // del archivo (sale en los errores)
    std::vector<ShaderProperty> properties;
    std::string code;  // el codigo, sin las lineas "property" (mismas lineas)
    bool has_vertex = false;
    SurfaceDomain domain = SurfaceDomain::Opaque;  // linea "domain transparent"
    // Sin luz: "domain unlit" (opaco: modelo 8 del G-buffer, color tal cual mas
    // emision) o "domain transparent unlit" (lo transparente sin sol, luces ni
    // sonda). "domain transparent" a secas va iluminado.
    bool unlit = false;
};

// SPIR-V de un .crshader. shadow_vertex vacio: sin vertex() (la sombra es la
// estandar).
struct SurfaceShaderPrograms {
    std::vector<std::uint32_t> vertex;
    std::vector<std::uint32_t> fragment;
    std::vector<std::uint32_t> shadow_vertex;
};

// Lee un .crshader. Los errores llevan "archivo:linea: ...".
bool parseSurfaceShader(const std::string& text, const std::string& name, SurfaceShaderSource& out,
                        std::string* error = nullptr);
bool loadSurfaceShader(const std::filesystem::path& file, SurfaceShaderSource& out, std::string* error = nullptr);

// El GLSL completo de un stage: la plantilla (surface.vert/.frag de
// `template_dir`, que es shaders/source junto al ejecutable) con el codigo del
// usuario y las propiedades como #define.
bool generateSurfaceGlsl(const SurfaceShaderSource& shader, bool vertex_stage, const std::filesystem::path& template_dir,
                         std::string& glsl, std::string* error = nullptr);
bool generateSurfaceGlsl(const SurfaceShaderSource& shader, SurfaceStage stage, const std::filesystem::path& template_dir,
                         std::string& glsl, std::string* error = nullptr);

// Genera y compila los dos stages a SPIR-V (shaderc). Los errores de
// compilacion apuntan a las lineas del .crshader.
bool compileSurfaceShader(const SurfaceShaderSource& shader, const std::filesystem::path& template_dir,
                          std::vector<std::uint32_t>& vertex_spirv, std::vector<std::uint32_t>& fragment_spirv,
                          std::string* error = nullptr);
// Los dos stages y, con vertex(), el de la sombra.
bool compileSurfaceShader(const SurfaceShaderSource& shader, const std::filesystem::path& template_dir,
                          SurfaceShaderPrograms& programs, std::string* error = nullptr);
// Exportar: deja en `folder` el SPIR-V de esos stages con los nombres que buscara el
// juego (gfx::shaders::shipSpirv) y anade los archivos a `files`.
bool shipSurfaceShader(const SurfaceShaderSource& shader, const std::filesystem::path& template_dir,
                       const std::filesystem::path& folder, std::vector<std::filesystem::path>& files,
                       std::string* error = nullptr);

// SPIR-V ya compilado junto al .crshader (<archivo>.vert.spv y .frag.spv):
// el juego exportado a Android no tiene compilador y usa estos (los escribe
// el editor al exportar con writePrecompiledSurfaceShader).
bool loadPrecompiledSurfaceShader(const std::filesystem::path& crshader, std::vector<std::uint32_t>& vertex_spirv,
                                  std::vector<std::uint32_t>& fragment_spirv);
// Igual, y la sombra (<archivo>.shadow.vert.spv) si esta: sin ella, la
// estandar.
bool loadPrecompiledSurfaceShader(const std::filesystem::path& crshader, SurfaceShaderPrograms& programs);
bool writePrecompiledSurfaceShader(const std::filesystem::path& vertex_file, const std::filesystem::path& fragment_file,
                                   const std::vector<std::uint32_t>& vertex_spirv,
                                   const std::vector<std::uint32_t>& fragment_spirv);
// La sombra precompilada (<archivo>.shadow.vert.spv): solo si el .crshader
// tiene vertex() y es opaco (programs.shadow_vertex no vacio).
bool writePrecompiledSurfaceShadow(const std::filesystem::path& shadow_file,
                                   const std::vector<std::uint32_t>& shadow_spirv);

// shaders/source junto al ejecutable.
std::filesystem::path surfaceTemplateDirectory();

// Contenido de un .crshader nuevo (Proyecto > Crear > Shader).
std::string surfaceShaderTemplate(const std::string& name);

}  // namespace cramion::assets

#endif  // CRAMION_CORE_ASSET_SURFACE_SHADER_H
