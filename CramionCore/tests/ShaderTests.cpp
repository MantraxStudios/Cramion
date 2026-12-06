// Pruebas de los shaders de superficie del usuario (consola, sin GPU): leer
// un .crshader (propiedades y errores), montarlo con las plantillas del motor,
// compilarlo con shaderc y que los errores apunten a su linea. Tambien el
// shader nuevo por defecto y el .crmat con shader. Y los del terreno (TERRENO
// 3.0): sus variantes en el SPIR-V de los dos modos (normal y compatible).
// Devuelve 0 si todo va.

#include "CramionCore/asset/MaterialAsset.h"
#include "CramionCore/asset/SurfaceShader.h"

#include <CramionFX/vk/ShaderCompiler.h>
#include <CramionFX/vk/TransparentFog.h>
#include <CramionFX/vk/VulkanShader.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace cramion;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what, const std::string& detail = {}) {
    ++checks;
    std::printf("  %s %s%s%s\n", condition ? "OK   " : "FALLO", what, condition || detail.empty() ? "" : "  -> ",
                condition ? "" : detail.c_str());
    if (!condition) ++failures;
}

// Cramion 3.0 (v3-transparentes): los (set, binding) que declara un SPIR-V
// (OpDecorate DescriptorSet / Binding de cada variable).
std::vector<std::pair<std::uint32_t, std::uint32_t>> spirvBindings(const std::vector<std::uint32_t>& words) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    if (words.size() < 5 || words[0] != 0x07230203u) return out;
    struct Decorations {
        std::uint32_t set = UINT32_MAX;
        std::uint32_t binding = UINT32_MAX;
    };
    std::vector<std::pair<std::uint32_t, Decorations>> ids;
    const auto find = [&](std::uint32_t id) -> Decorations& {
        for (auto& [key, value] : ids) {
            if (key == id) return value;
        }
        ids.push_back({id, Decorations{}});
        return ids.back().second;
    };
    for (std::size_t i = 5; i < words.size();) {
        const std::uint32_t count = words[i] >> 16u;
        const std::uint32_t opcode = words[i] & 0xFFFFu;
        if (count == 0 || i + count > words.size()) break;
        if (opcode == 71u && count >= 4) {  // OpDecorate <id> <decoracion> <valor>
            if (words[i + 2] == 34u) find(words[i + 1]).set = words[i + 3];      // DescriptorSet
            if (words[i + 2] == 33u) find(words[i + 1]).binding = words[i + 3];  // Binding
        }
        i += count;
    }
    for (const auto& [id, d] : ids) {
        if (d.set != UINT32_MAX && d.binding != UINT32_MAX) out.emplace_back(d.set, d.binding);
    }
    return out;
}

std::vector<std::uint32_t> readSpirv(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return {};
    const std::streamsize size = file.tellg();
    std::vector<std::uint32_t> words(static_cast<std::size_t>(size) / 4u);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(words.size() * 4u));
    return words;
}

bool hasBinding(const std::vector<std::pair<std::uint32_t, std::uint32_t>>& bindings, std::uint32_t set,
                std::uint32_t binding) {
    return std::find(bindings.begin(), bindings.end(), std::make_pair(set, binding)) != bindings.end();
}

// Las constantes de especializacion (SpecId) y las salidas (Location de las
// variables Output) de un SPIR-V.
std::vector<std::uint32_t> spirvSpecIds(const std::vector<std::uint32_t>& words) {
    std::vector<std::uint32_t> out;
    if (words.size() < 5 || words[0] != 0x07230203u) return out;
    for (std::size_t i = 5; i < words.size();) {
        const std::uint32_t count = words[i] >> 16u;
        const std::uint32_t opcode = words[i] & 0xFFFFu;
        if (count == 0 || i + count > words.size()) break;
        if (opcode == 71u && count >= 4 && words[i + 2] == 1u) out.push_back(words[i + 3]);  // SpecId
        i += count;
    }
    return out;
}

std::vector<std::uint32_t> spirvOutputLocations(const std::vector<std::uint32_t>& words) {
    std::vector<std::uint32_t> out;
    if (words.size() < 5 || words[0] != 0x07230203u) return out;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> locations;  // id, Location
    std::vector<std::uint32_t> outputs;                              // ids de las variables Output
    for (std::size_t i = 5; i < words.size();) {
        const std::uint32_t count = words[i] >> 16u;
        const std::uint32_t opcode = words[i] & 0xFFFFu;
        if (count == 0 || i + count > words.size()) break;
        if (opcode == 71u && count >= 4 && words[i + 2] == 30u) locations.emplace_back(words[i + 1], words[i + 3]);
        if (opcode == 59u && count >= 4 && words[i + 3] == 3u) outputs.push_back(words[i + 2]);  // OpVariable Output
        i += count;
    }
    for (const auto& [id, location] : locations) {
        if (std::find(outputs.begin(), outputs.end(), id) != outputs.end()) out.push_back(location);
    }
    return out;
}

bool contains(const std::vector<std::uint32_t>& list, std::uint32_t value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

const char* kHologram = R"(// Holograma
property color tinte = 0.2, 0.8, 1.0
property range velocidad = 2.0 (0, 10)
property float bandas = 40
property vector viento = 1, 0, 0
property texture ruido

void surface(inout Surface s) {
    float linea = 0.5 + 0.5 * sin(s.worldPosition.y * bandas - TIME * velocidad);
    s.albedo = mix(s.albedo, tinte, 0.5);
    s.emission = tinte * linea * texture(ruido, s.uv).r + tinte * fresnel(s, 3.0);
    s.alpha = linea > 0.1 ? 1.0 : 0.0;
    float d = dFdx(s.uv.x);  // solo en fragmentos: no debe romper los vertices
    s.roughness += d * 0.0;
}

void vertex(inout Vertex v) {
    v.position += viento * sin(TIME + v.position.y) * 0.05 * noise(v.position);
}
)";

// Lo que interesa de un SPIR-V: constantes de especializacion (SpecId),
// set/binding y location de cada variable, y su clase (1 entrada, 3 salida).
struct SpirvInfo {
    bool valid = false;
    std::set<std::uint32_t> spec_ids;
    std::map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> bindings;  // id -> (set, binding)
    std::map<std::uint32_t, std::uint32_t> locations;                          // id -> location
    std::map<std::uint32_t, std::uint32_t> storage;                            // id -> storage class
};

SpirvInfo inspectSpirv(const std::filesystem::path& file) {
    SpirvInfo info;
    std::ifstream in(file, std::ios::binary);
    std::vector<std::uint32_t> words;
    std::uint32_t word = 0;
    while (in.read(reinterpret_cast<char*>(&word), sizeof(word))) words.push_back(word);
    if (words.size() < 5 || words[0] != 0x07230203u) return info;
    info.valid = true;
    std::map<std::uint32_t, std::uint32_t> sets;
    std::map<std::uint32_t, std::uint32_t> binds;
    for (std::size_t i = 5; i < words.size();) {
        const std::uint32_t count = words[i] >> 16;
        const std::uint32_t op = words[i] & 0xffffu;
        if (count == 0 || i + count > words.size()) break;
        if (op == 71 && count >= 4) {  // OpDecorate id decoracion valor
            const std::uint32_t id = words[i + 1];
            const std::uint32_t decoration = words[i + 2];
            const std::uint32_t value = words[i + 3];
            if (decoration == 1) info.spec_ids.insert(value);  // SpecId
            if (decoration == 30) info.locations[id] = value;  // Location
            if (decoration == 33) binds[id] = value;           // Binding
            if (decoration == 34) sets[id] = value;            // DescriptorSet
        }
        if (op == 59 && count >= 4) info.storage[words[i + 2]] = words[i + 3];  // OpVariable tipo id clase
        i += count;
    }
    for (const auto& [id, binding] : binds) info.bindings[id] = {sets.count(id) != 0 ? sets[id] : 0u, binding};
    return info;
}

bool hasBinding(const SpirvInfo& s, std::uint32_t set, std::uint32_t binding) {
    for (const auto& [id, b] : s.bindings) {
        if (b.first == set && b.second == binding) return true;
    }
    return false;
}

bool hasOutput(const SpirvInfo& s, std::uint32_t location) {
    for (const auto& [id, l] : s.locations) {
        const auto it = s.storage.find(id);
        if (l == location && it != s.storage.end() && it->second == 3u) return true;
    }
    return false;
}

// Los shaders del terreno que compila CMake (glslc), junto al ejecutable: la
// mascara de agujeros (binding 6), las constantes de las variantes (20
// agujeros, 21 triplanar y mezcla por altura), la sombra con agujeros y el
// faldon (location 4), en los dos modos.
void testTerrainShaders(const std::filesystem::path& shader_dir) {
    std::printf("Terreno: agujeros, triplanar y mezcla por altura (SPIR-V)\n");
    for (const char* mode : {"", "compat"}) {
        const std::filesystem::path dir = *mode != '\0' ? shader_dir / mode : shader_dir;
        const std::string tag = *mode != '\0' ? " (modo compatible)" : "";
        const SpirvInfo frag = inspectSpirv(dir / "terrain.frag.spv");
        check(frag.valid && frag.spec_ids.count(20) == 1 && frag.spec_ids.count(21) == 1,
              ("terrain.frag: variantes 20 y 21" + tag).c_str(), (dir / "terrain.frag.spv").string());
        check(frag.valid && hasBinding(frag, 1, 6), ("terrain.frag: mascara de agujeros (set 1, binding 6)" + tag).c_str());
        const SpirvInfo shadow = inspectSpirv(dir / "terrain_shadow.frag.spv");
        check(shadow.valid && hasBinding(shadow, 1, 6), ("terrain_shadow.frag con la mascara" + tag).c_str(),
              (dir / "terrain_shadow.frag.spv").string());
        const SpirvInfo vert = inspectSpirv(dir / "terrain.vert.spv");
        check(vert.valid && hasOutput(vert, 4), ("terrain.vert: el faldon (location 4)" + tag).c_str());
        const SpirvInfo grass = inspectSpirv(dir / "grass_cull.comp.spv");
        check(grass.valid && hasBinding(grass, 0, 6), ("grass_cull.comp: sin hierba en los agujeros" + tag).c_str());
    }
}

}  // namespace

int main(int argc, char** argv) {
    // Con archivos .crshader: solo los compila (los ejemplos del manual).
    if (argc > 1 && std::filesystem::path(argv[1]).extension() == assets::kSurfaceShaderExtension) {
        int bad = 0;
        for (int i = 1; i < argc; ++i) {
            assets::SurfaceShaderSource s;
            std::vector<std::uint32_t> vertex, fragment;
            std::string e;
            if (!assets::loadSurfaceShader(argv[i], s, &e) ||
                !assets::compileSurfaceShader(s, assets::surfaceTemplateDirectory(), vertex, fragment, &e)) {
                ++bad;
                std::printf("  FALLO %s\n%s\n", argv[i], e.c_str());
            }
        }
        std::printf("%d shaders, %d no compilan\n", argc - 1, bad);
        return bad == 0 ? 0 : 1;
    }
    // Plantillas: shaders/source junto al motor (el primer argumento puede
    // dar otra carpeta, p. ej. build/CramionFX/shaders/source).
    const std::filesystem::path templates =
        argc > 1 ? std::filesystem::path(argv[1]) : assets::surfaceTemplateDirectory();

    std::printf("Leer .crshader\n");
    assets::SurfaceShaderSource shader;
    std::string error;
    const bool parsed = assets::parseSurfaceShader(kHologram, "Holograma.crshader", shader, &error);
    check(parsed && shader.properties.size() == 5 && shader.has_vertex, "propiedades y funcion vertex", error);
    if (parsed) {
        const auto& p = shader.properties;
        check(p[0].type == assets::ShaderPropertyType::Color && p[0].slot == 0 && p[0].value.y == 0.8f,
              "color con su valor por defecto");
        check(p[1].type == assets::ShaderPropertyType::Range && p[1].min == 0.0f && p[1].max == 10.0f &&
                  p[1].value.x == 2.0f && p[1].slot == 1,
              "range con sus limites");
        check(p[4].type == assets::ShaderPropertyType::Texture && p[4].slot == 0, "texture en su propia ranura");
        check(shader.code.find("property") == std::string::npos &&
                  std::count(shader.code.begin(), shader.code.end(), '\n') ==
                      std::count(kHologram, kHologram + std::char_traits<char>::length(kHologram), '\n'),
              "el codigo conserva las lineas (errores en su sitio)");
    }
    const auto parse_error = [](const char* text) {
        assets::SurfaceShaderSource s;
        std::string e;
        return assets::parseSurfaceShader(text, "Malo.crshader", s, &e) ? std::string{} : e;
    };
    check(parse_error("property colour x = 1\nvoid surface(inout Surface s) {}").find("Malo.crshader:1:") == 0,
          "tipo desconocido: error con archivo y linea", parse_error("property colour x = 1\nvoid surface(inout Surface s) {}"));
    check(parse_error("property range x = 1\nvoid surface(inout Surface s) {}").find("limites") != std::string::npos,
          "range sin limites");
    check(parse_error("void vertex(inout Vertex v) {}").find("surface") != std::string::npos, "falta surface()");
    check(parse_error("property float a\nproperty float a\nvoid surface(inout Surface s) {}").find(":2:") != std::string::npos,
          "propiedad repetida");
    {
        // E11: 16 propiedades de numeros valen; la 17.a da un error que nombra
        // el shader, la propiedad y el limite (antes: 8 y un error de glslang).
        std::string sixteen, seventeen;
        for (int i = 0; i < 17; ++i) {
            const std::string line = "property float p" + std::to_string(i) + " = 1\n";
            if (i < 16) sixteen += line;
            seventeen += line;
        }
        sixteen += "void surface(inout Surface s) {}";
        seventeen += "void surface(inout Surface s) {}";
        const std::string too_many = parse_error(seventeen.c_str());
        check(parse_error(sixteen.c_str()).empty(), "16 propiedades de numeros", parse_error(sixteen.c_str()));
        check(too_many.find("Malo.crshader:17:") == 0 && too_many.find("p16") != std::string::npos &&
                  too_many.find("16") != std::string::npos,
              "la 17.a propiedad: error claro con shader, linea y limite", too_many);
    }

    std::printf("Montar y compilar (shaderc)\n");
    std::string vertex_glsl, fragment_glsl;
    const bool generated = assets::generateSurfaceGlsl(shader, true, templates, vertex_glsl, &error) &&
                           assets::generateSurfaceGlsl(shader, false, templates, fragment_glsl, &error);
    check(generated && fragment_glsl.find("#define tinte (CRAMION_PARAM(0).xyz)") != std::string::npos &&
              fragment_glsl.find("#define ruido cramion_texture0") != std::string::npos &&
              vertex_glsl.find("dFdx") == std::string::npos && vertex_glsl.find("CRAMION_HAS_VERTEX 1") != std::string::npos,
          "plantillas con las propiedades; los vertices sin surface()", error);
    if (!gfx::shaders::compilerAvailable()) {
        std::string why;
        std::vector<std::uint32_t> none;
        gfx::shaders::compile("", gfx::shaders::Stage::Vertex, "x", none, why);
        check(false, "shaderc_shared.dll disponible", why);
    } else {
        std::vector<std::uint32_t> vertex, fragment;
        const bool compiled = assets::compileSurfaceShader(shader, templates, vertex, fragment, &error);
        check(compiled && vertex.size() > 100 && fragment.size() > 100 && fragment[0] == 0x07230203u,
              "compila a SPIR-V los dos stages", error);

        assets::SurfaceShaderSource broken;
        assets::parseSurfaceShader("property float fuerza = 1\n\nvoid surface(inout Surface s) {\n    s.albedo = colorQueNoExiste;\n}\n",
                                   "Roto.crshader", broken, nullptr);
        std::string compile_error;
        const bool bad = assets::compileSurfaceShader(broken, templates, vertex, fragment, &compile_error);
        check(!bad && compile_error.find("Roto.crshader:4:") != std::string::npos &&
                  compile_error.find("colorQueNoExiste") != std::string::npos,
              "un error de GLSL dice su archivo y su linea", compile_error);

        assets::SurfaceShaderSource fresh;
        const bool fresh_ok = assets::parseSurfaceShader(assets::surfaceShaderTemplate("Nuevo"), "Nuevo.crshader", fresh, &error) &&
                              assets::compileSurfaceShader(fresh, templates, vertex, fragment, &error);
        check(fresh_ok && fresh.properties.size() == 3 && !fresh.has_vertex, "el shader nuevo por defecto compila", error);

        // Con vertex() de ejemplo descomentado.
        std::string with_vertex = assets::surfaceShaderTemplate("Olas");
        for (const char* line : {"// void vertex", "//     v.position", "// }"}) {
            const std::size_t at = with_vertex.find(line);
            if (at != std::string::npos) with_vertex.erase(at, 3);
        }
        const bool olas_ok = assets::parseSurfaceShader(with_vertex, "Olas.crshader", fresh, &error) &&
                             fresh.has_vertex && assets::compileSurfaceShader(fresh, templates, vertex, fragment, &error);
        check(olas_ok, "y con su vertex() de ejemplo", error);
    }

    std::printf("Material con shader\n");
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cramion_shader_tests";
    std::filesystem::create_directories(dir);
    assets::MaterialAsset m;
    m.shader = "Shaders/Holograma.crshader";
    m.shader_values["tinte"] = core::Vec4{1.0f, 0.0f, 0.5f, 0.0f};
    m.shader_textures["ruido"] = "Texturas/ruido.png";
    const std::uint64_t before = assets::materialStructureHash(m);
    bool saved = assets::saveMaterial(m, dir / "Holo.crmat", &error);
    assets::MaterialAsset loaded;
    saved = saved && assets::loadMaterial(dir / "Holo.crmat", loaded, &error);
    check(saved && loaded.shader == m.shader && loaded.shader_values["tinte"].z == 0.5f &&
              loaded.shader_textures["ruido"] == "Texturas/ruido.png",
          "el .crmat guarda el shader, sus valores y sus texturas", error);
    loaded.shader_values["tinte"].x = 0.25f;
    check(assets::materialStructureHash(loaded) == before, "cambiar un valor no obliga a volver a subir el modelo");
    loaded.shader_textures["ruido"] = "otra.png";
    check(assets::materialStructureHash(loaded) != before, "cambiar una textura si");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    // Los .spv de CMake: la carpeta de las plantillas es <shaders>/source.
    testTerrainShaders(templates.parent_path());

    // --- Cramion 3.0 (v3-transparentes): niebla de lo transparente ---
    // Los shaders del motor ya compilados (las dos variantes: la normal y la
    // del modo compatible, shaders/compat): cada transparente declara el set
    // de TransparentFog en el sitio que le enlaza su pasada; el volumen de
    // froxels (binding 2) solo fuera del modo compatible.
    std::printf("Niebla de lo transparente (Cramion 3.0)\n");
    {
        const std::filesystem::path shader_dir = gfx::shaders::directory();
        struct FogShader {
            const char* file;
            std::uint32_t set;
        };
        const FogShader fog_shaders[] = {{"particle.frag.spv", 0}, {"sprite.frag.spv", 2}, {"vfx.frag.spv", 1},
                                         {"glass.frag.spv", 3},    {"water.frag.spv", 3}};
        for (const FogShader& shader : fog_shaders) {
            const auto full = spirvBindings(readSpirv(shader_dir / shader.file));
            const auto lite = spirvBindings(readSpirv(shader_dir / "compat" / shader.file));
            const std::uint32_t froxel = gfx::TransparentFog::kFroxelBinding;
            check(hasBinding(full, shader.set, gfx::TransparentFog::kFogBinding) &&
                      hasBinding(full, shader.set, gfx::TransparentFog::kSkyBinding) &&
                      hasBinding(full, shader.set, froxel),
                  (std::string(shader.file) + ": la niebla en su set, con los froxels").c_str(),
                  std::to_string(full.size()) + " bindings");
            check(hasBinding(lite, shader.set, gfx::TransparentFog::kFogBinding) &&
                      hasBinding(lite, shader.set, gfx::TransparentFog::kSkyBinding) &&
                      !hasBinding(lite, shader.set, froxel),
                  (std::string(shader.file) + " (modo compatible): solo la niebla analitica").c_str(),
                  std::to_string(lite.size()) + " bindings");
        }
        const auto froxels = spirvBindings(readSpirv(shader_dir / "volumetric_froxels.comp.spv"));
        check(hasBinding(froxels, 0, gfx::TransparentFog::kFroxelImageBinding) && hasBinding(froxels, 0, 1) &&
                  hasBinding(froxels, 0, 9),
              "volumetric_froxels.comp: las luces de volumetric.frag y el volumen (binding 10)");
        check(!readSpirv(shader_dir / "compat" / "volumetric_froxels.comp.spv").empty(),
              "volumetric_froxels.comp tambien compila en el modo compatible");
        const auto volumetric = spirvBindings(readSpirv(shader_dir / "volumetric.frag.spv"));
        check(hasBinding(volumetric, 0, 4) && hasBinding(volumetric, 0, 9) && !hasBinding(volumetric, 0, 10),
              "volumetric.frag sigue con sus 10 bindings (volumetric_common.glsl)");

        // Un .crshader de domain transparent (surface_forward.frag): la
        // niebla comun entra por transparent_fog.glsl (set 3 del vidrio).
        if (gfx::shaders::compilerAvailable()) {
            assets::SurfaceShaderSource glass_like;
            std::vector<std::uint32_t> vertex, fragment;
            const bool ok = assets::parseSurfaceShader(
                                "domain transparent\nproperty color tinte = 0.2, 0.6, 1.0\n\nvoid surface(inout Surface s) {\n"
                                "    s.albedo = tinte;\n    s.alpha = 0.4;\n}\n",
                                "Cristal.crshader", glass_like, &error) &&
                            assets::compileSurfaceShader(glass_like, templates, vertex, fragment, &error);
            const auto bindings = spirvBindings(fragment);
            check(ok && hasBinding(bindings, 3, gfx::TransparentFog::kFogBinding) &&
                      hasBinding(bindings, 3, gfx::TransparentFog::kSkyBinding),
                  "un .crshader transparente compila con la niebla comun (set 3)", error);
        }
    }

    // --- Cramion 3.0 (v3-transparentes): OIT de las particulas y los VFX ---
    // render.Oit: particle.frag (constante 1) y vfx.frag (constante 20) con
    // una segunda salida (el peso, OitPass.h) solo fuera del modo compatible:
    // alli los pipelines siguen con una sola salida y sin la constante.
    std::printf("OIT de particulas y VFX (Cramion 3.0)\n");
    {
        const std::filesystem::path shader_dir = gfx::shaders::directory();
        struct OitShader {
            const char* file;
            std::uint32_t spec_id;
        };
        const OitShader oit_shaders[] = {{"particle.frag.spv", 1}, {"vfx.frag.spv", 20}};
        for (const OitShader& shader : oit_shaders) {
            const std::vector<std::uint32_t> full = readSpirv(shader_dir / shader.file);
            const std::vector<std::uint32_t> lite = readSpirv(shader_dir / "compat" / shader.file);
            check(contains(spirvSpecIds(full), shader.spec_id) && contains(spirvOutputLocations(full), 1u),
                  (std::string(shader.file) + ": la constante del OIT y la salida del peso").c_str());
            check(!lite.empty() && !contains(spirvSpecIds(lite), shader.spec_id) &&
                      !contains(spirvOutputLocations(lite), 1u) && contains(spirvOutputLocations(lite), 0u),
                  (std::string(shader.file) + " (modo compatible): sin OIT, una sola salida").c_str());
        }
        const std::vector<std::uint32_t> composite = readSpirv(shader_dir / "oit_composite.frag.spv");
        const auto composite_bindings = spirvBindings(composite);
        check(hasBinding(composite_bindings, 0, 0) && hasBinding(composite_bindings, 0, 1) &&
                  spirvOutputLocations(composite) == std::vector<std::uint32_t>{0u},
              "oit_composite.frag: acumulado y peso (set 0), una salida");
        check(!readSpirv(shader_dir / "compat" / "oit_composite.frag.spv").empty(),
              "oit_composite.frag tambien compila en el modo compatible");
    }

    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
