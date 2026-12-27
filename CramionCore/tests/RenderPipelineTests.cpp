// Pruebas del cambio de pipeline y de los mandos del PSX (consola, sin GPU):
// los nombres, los limites, la resolucion de la imagen, las CVars por las que
// pasan todos los que los cambian y que los shaders sigan con las constantes de
// C++. Devuelve 0 si todo va.

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/ComponentPresets.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/RenderPipelineSettings.h"
#include "CramionCore/ecs/World.h"

#include <CramionFX/vk/GpuTypes.h>
#include <CramionFX/vk/PostProcessSettings.h>
#include <CramionFX/vk/RenderPipeline.h>
#include <CramionFX/vk/VulkanCompat.h>

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <regex>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace cramion;
using gfx::PsxSettings;
using gfx::RenderPipeline;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what, const std::string& detail = {}) {
    ++checks;
    std::printf("  %s %s%s%s\n", condition ? "OK   " : "FALLO", what, condition || detail.empty() ? "" : "  -> ",
                condition ? "" : detail.c_str());
    if (!condition) ++failures;
}

cvar::Registry& registry() { return cvar::Registry::instance(); }

void testNames() {
    std::printf("Nombres del pipeline\n");
    RenderPipeline p = RenderPipeline::Realistic;
    check(gfx::renderPipelineFromName("psx", p) && p == RenderPipeline::Psx, "\"psx\"");
    check(gfx::renderPipelineFromName("realistic", p) && p == RenderPipeline::Realistic, "\"realistic\"");
    check(gfx::renderPipelineFromName("1", p) && p == RenderPipeline::Psx, "\"1\"");
    check(!gfx::renderPipelineFromName("ps9", p) && p == RenderPipeline::Psx, "uno que no existe no toca nada");
    for (const RenderPipeline each : {RenderPipeline::Realistic, RenderPipeline::Psx}) {
        RenderPipeline back = RenderPipeline::Realistic;
        check(gfx::renderPipelineFromName(gfx::renderPipelineName(each), back) && back == each,
              "el nombre que se guarda se vuelve a leer", gfx::renderPipelineName(each));
    }
}

void testLimits() {
    std::printf("Limites de los mandos\n");
    PsxSettings wild;
    wild.lines = 0;
    wild.vertex_snap = std::numeric_limits<float>::quiet_NaN();
    wild.affine = -3.0f;
    wild.texture_size = 1;
    wild.color_bits = 40;
    wild.fog_start = 90.0f;
    wild.fog_end = 10.0f;
    wild.ambient = std::numeric_limits<float>::infinity();
    wild.triangles = 3;
    wild.depth_sort = -1.0f;
    wild.fixed_point = 50.0f;
    wild.lights = 900;
    const PsxSettings clean = gfx::clampPsxSettings(wild);
    check(clean.lines == 120, "las lineas, al menos 120");
    check(clean.vertex_snap == PsxSettings{}.vertex_snap, "un NaN vuelve al de fabrica");
    check(clean.affine == 0.0f, "lo negativo, a cero");
    check(clean.texture_size == 8 && clean.color_bits == 8, "texturas y bits dentro de lo que aguantan");
    check(clean.fog_end > clean.fog_start, "la niebla acaba despues de empezar");
    check(clean.ambient == 8.0f, "un infinito, al limite");
    check(clean.triangles == 32 && clean.lights == 32, "ni un modelo de tres triangulos ni mas luces de las que caben");
    check(clean.depth_sort == 0.0f && clean.fixed_point == 1.0f, "y las dos rejillas de profundidad, con las suyas");
    wild.triangles = -5;
    check(gfx::clampPsxSettings(wild).triangles == 0, "menos de cero triangulos: sin limite");
    check(gfx::clampPsxSettings(PsxSettings{}) == PsxSettings{}, "los de fabrica ya cumplen");
}

void testResolution() {
    std::printf("Resolucion de la imagen\n");
    const PsxSettings standard;
    const gfx::PsxExtent wide = gfx::psxExtent(standard, 1920, 1080);
    check(wide.width == 427 && wide.height == 240, "16:9 a 240 lineas", std::to_string(wide.width));
    const gfx::PsxExtent square = gfx::psxExtent(standard, 1024, 768);
    check(square.width == 320 && square.height == 240, "4:3 a 240 lineas: los 320 x 240 de la consola");
    const gfx::PsxExtent tiny = gfx::psxExtent(standard, 200, 100);
    check(tiny.width == 200 && tiny.height == 100, "nunca mas lineas que la ventana");
    const gfx::PsxExtent none = gfx::psxExtent(standard, 0, 0);
    check(none.width >= 1 && none.height >= 1, "una ventana de cero no da una imagen de cero");
}

void testSettings() {
    std::printf("CVars\n");
    check(ecs::renderPipeline() == RenderPipeline::Realistic, "de fabrica, el realista");
    check(ecs::psxSettings() == PsxSettings{}, "los mandos de fabrica son los de PsxSettings");

    // La consola lo cambia y lo lee el resto.
    std::string error;
    check(registry().set("render.Pipeline", "1", &error) && ecs::renderPipeline() == RenderPipeline::Psx,
          "la consola cambia el pipeline", error);
    ecs::setRenderPipeline(RenderPipeline::Realistic);
    check(registry().find("render.Pipeline")->toString() == "0", "y el codigo, la consola");

    std::set<std::string> keys;
    bool described = true;
    for (const ecs::PsxKnob& knob : ecs::psxKnobs()) {
        keys.insert(knob.key);
        described = described && std::string(knob.key).rfind("psx_", 0) == 0 && !knob.value->description().empty() &&
                    knob.value->name().rfind("render.psx.", 0) == 0;
    }
    check(keys.size() == ecs::psxKnobs().size() && described, "cada mando con su clave psx_ y su explicacion");
    check(ecs::findPsxKnob("psx_lines") != nullptr && ecs::findPsxKnob("psx_nada") == nullptr, "se buscan por su clave");

    // Un mando por cada campo de PsxSettings (la niebla de color cuenta uno):
    // todos distintos, guardados como texto y leidos de vuelta.
    PsxSettings other;
    other.lines = 480;
    other.vertex_snap = 2.5f;
    other.affine = 0.25f;
    other.texture_size = 64;
    other.texture_mips = !other.texture_mips;
    other.color_bits = 4;
    other.dither = 0.5f;
    other.vertex_lighting = !other.vertex_lighting;
    other.shadows = !other.shadows;
    other.fog = 0.75f;
    other.fog_start = 12.0f;
    other.fog_end = 80.0f;
    other.fog_sky_color = !other.fog_sky_color;
    other.fog_color[0] = 1.0f;
    other.fog_color[1] = 128.0f / 255.0f;
    other.fog_color[2] = 0.0f;
    other.ambient = 1.5f;
    other.triangles = 600;
    other.fixed_point = 0.015625f;
    other.depth_sort = 0.5f;
    other.draw_distance = 60.0f;
    other.flat_shading = !other.flat_shading;
    other.lights = 3;
    other.crt = 0.4f;
    other.crt_curve = 0.5f;
    other.crt_scanlines = 0.25f;
    other.crt_phosphor = 0.75f;
    other.crt_bleed = 0.0f;
    ecs::setPsxSettings(other);
    bool all_changed = true;
    std::vector<std::pair<const ecs::PsxKnob*, std::string>> saved;
    for (const ecs::PsxKnob& knob : ecs::psxKnobs()) {
        all_changed = all_changed && !knob.value->isDefault();
        saved.emplace_back(&knob, knob.value->toString());
    }
    check(all_changed, "todos los campos pasan por un mando");
    ecs::setPsxSettings(PsxSettings{});
    for (const auto& [knob, text] : saved) knob->value->fromString(text);
    const PsxSettings back = ecs::psxSettings();
    check(std::fabs(back.fog_color[1] - other.fog_color[1]) < 0.003f, "el color, de vuelta desde el texto");
    PsxSettings same_color = back;
    for (int i = 0; i < 3; ++i) same_color.fog_color[i] = other.fog_color[i];
    check(same_color == other, "guardados como texto y leidos, los mismos");
    ecs::setPsxSettings(PsxSettings{});
    check(ecs::psxSettings() == PsxSettings{}, "vuelta a los de fabrica");
}

void testColors() {
    std::printf("Colores\n");
    float color[3] = {0.5f, 0.5f, 0.5f};
    check(ecs::parseHexColor("#FF8000", color) && color[0] == 1.0f && std::fabs(color[1] - 0.502f) < 0.001f && color[2] == 0.0f,
          "#FF8000");
    check(ecs::hexColor(color) == "#FF8000", "y de vuelta", ecs::hexColor(color));
    check(ecs::parseHexColor("00ff00", color) && color[1] == 1.0f, "sin # y en minusculas");
    check(!ecs::parseHexColor("#12", color) && !ecs::parseHexColor("#GG0000", color) && color[1] == 1.0f,
          "lo que no es un color no toca nada");
}

bool isNear(float a, float b) { return std::fabs(a - b) < 1e-3f; }

// La niebla con la que se dibuja: la del proyecto y la de la escena.
void testAir() {
    std::printf("Niebla del proyecto y de la escena\n");
    PsxSettings project;
    project.fog_start = 40.0f;
    project.fog_end = 160.0f;
    gfx::PsxPostSettings scene;
    scene.fog_start = 2.0f;
    scene.fog_end = 20.0f;
    scene.fog_color = core::Vec3{1.0f, 0.0f, 0.0f};
    gfx::PsxAir air = gfx::psxAir(project, scene);
    check(isNear(air.start, 40.0f) && isNear(air.end, 160.0f) && isNear(air.sky, 1.0f), "sin niebla propia, la del proyecto");
    scene.own_fog = true;
    air = gfx::psxAir(project, scene);
    check(isNear(air.start, 2.0f) && isNear(air.end, 20.0f) && isNear(air.sky, 0.0f) && isNear(air.color.x, 1.0f), "con ella, la de la escena");
    scene.own_fog_weight = 0.5f;
    air = gfx::psxAir(project, scene);
    check(isNear(air.start, 21.0f) && isNear(air.end, 90.0f) && isNear(air.sky, 0.5f), "al entrar en un volumen, a medio camino");
    scene.own_fog_weight = 1.0f;
    scene.fog_end = std::numeric_limits<float>::quiet_NaN();
    scene.ambient = 0.5f;
    air = gfx::psxAir(project, scene);
    check(std::isfinite(air.end) && air.end > air.start && isNear(air.ambient, 0.5f), "un NaN de un script no la rompe");

    gfx::PsxPostSettings post;
    check(gfx::psxPostNeutral(post), "el post-procesado de fabrica no hace nada (y no cuesta su pasada)");
    post.vhs = 1.0f;
    post.fade = 1.0f;
    check(gfx::psxPostNeutral(post), "la cinta y el fundido van en el pase final");
    post.mosaic = 4;
    check(!gfx::psxPostNeutral(post), "un mosaico si la necesita");
}

// Los volumenes mezclan cada seccion del PSX por separado.
void testVolumes() {
    std::printf("Volumenes en PSX\n");
    gfx::PostProcessSettings base;
    base.saturation = 1.3f;
    gfx::PostProcessSettings volume;
    volume.saturation = 0.0f;
    volume.psx.saturation = 0.0f;
    volume.psx.vhs = 1.0f;
    volume.psx.fade = 1.0f;
    volume.psx.own_fog = true;
    volume.psx.fog_start = 0.0f;
    volume.psx.fog_end = 10.0f;
    gfx::PostProcessSettings out = base;
    ecs::blendPostProcess(out, volume, 0.5f, ecs::kPostPsxColor);
    check(isNear(out.psx.saturation, 0.5f) && out.psx.vhs == 0.0f && out.psx.fade == 0.0f && !out.psx.own_fog,
          "solo la seccion marcada");
    check(isNear(out.saturation, 1.3f), "y sin tocar la gradacion del realista");
    ecs::blendPostProcess(out, volume, 0.5f, ecs::kPostPsxImage | ecs::kPostPsxFade | ecs::kPostPsxAir);
    check(isNear(out.psx.vhs, 0.5f) && isNear(out.psx.fade, 0.5f), "la cinta y el fundido, con el peso del volumen");
    PsxSettings project;
    const gfx::PsxAir half = gfx::psxAir(project, out.psx);
    check(isNear(half.end, 0.5f * (project.fog_end + 10.0f)), "la niebla entra poco a poco desde la del proyecto",
          std::to_string(half.end));
    ecs::blendPostProcess(out, volume, 1.0f, ecs::kPostPsxAir);
    check(isNear(gfx::psxAir(project, out.psx).end, 10.0f), "y dentro del todo, es la suya");
}

// Los presets de un pipeline no se llevan por delante lo del otro.
void testPresets() {
    std::printf("Presets del post-procesado\n");
    ecs::World world;
    ecs::Entity e = world.create("Post");
    ecs::PostProcessing& post = e.add<ecs::PostProcessing>();
    post.settings.psx.noise = 0.3f;
    post.settings.contrast = 1.77f;
    std::string error;
    int psx = 0;
    int realistic = 0;
    const std::vector<ecs::ComponentPreset> presets = ecs::builtinPresets("PostProcessing");
    for (const ecs::ComponentPreset& preset : presets) (preset.psx ? psx : realistic)++;
    check(psx >= 6 && realistic >= 6, "hay de los dos", std::to_string(psx) + " y " + std::to_string(realistic));
    bool kept = true;
    bool applied = true;
    for (const ecs::ComponentPreset& preset : presets) {
        ecs::PostProcessing before = e.get<ecs::PostProcessing>();
        applied = applied && ecs::applyPreset(world, e, preset, &error);
        const gfx::PostProcessSettings& now = e.get<ecs::PostProcessing>().settings;
        kept = kept && (preset.psx ? now.contrast == before.settings.contrast && now.bloom == before.settings.bloom
                                   : now.psx.noise == before.settings.psx.noise && now.psx.vhs == before.settings.psx.vhs);
    }
    check(applied, "todos se aplican", error);
    check(kept, "y cada uno deja como estaba lo del otro pipeline");
    for (const ecs::ComponentPreset& preset : presets) {
        if (preset.name == "PSX: pueblo con niebla") ecs::applyPreset(world, e, preset, &error);
    }
    const ecs::PostProcessing& foggy = e.get<ecs::PostProcessing>();
    check(foggy.settings.psx.own_fog && foggy.settings.psx.fog_end < 50.0f && foggy.settings.psx.vhs == 0.0f,
          "el del pueblo trae su niebla y nada del anterior");
}

// Lo que repiten los shaders: la constante de especializacion y el bloque.
void testShaders() {
    std::printf("Shaders\n");
    std::ifstream in(std::filesystem::path(CRAMION_SHADER_DIR) / "psx_common.glsl");
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    check(!source.empty(), "psx_common.glsl");
    std::smatch match;
    check(std::regex_search(source, match, std::regex(R"(constant_id\s*=\s*(\d+)\)\s*const\s+bool\s+kPsx\s*=\s*false)")) &&
              std::stoi(match[1]) == static_cast<int>(gfx::compat::kPsxConstant),
          "kPsx: la misma constante, apagada de fabrica");
    check(std::regex_search(source, match, std::regex(R"(kMaxPsxLights\s*=\s*(\d+))")) &&
              std::stoul(match[1]) == gfx::GpuPsx::kMaxLights,
          "las mismas luces en el bloque");
    check(sizeof(gfx::GpuPsx) % 16 == 0, "el bloque, en vec4 enteros (std140)");
    // Los vec4 de antes de las luces, los mismos en los dos lados.
    const std::size_t begin = source.find("uniform PsxBuffer");
    const std::size_t end = begin == std::string::npos ? begin : source.find("PsxLight lights[", begin);
    std::size_t vectors = 0;
    if (end != std::string::npos) {
        const std::string block = source.substr(begin, end - begin);
        const std::regex member(R"(\n\s*u?vec4\s+\w+;)");
        vectors = static_cast<std::size_t>(std::distance(std::sregex_iterator(block.begin(), block.end(), member), std::sregex_iterator()));
    }
    check(vectors * 16 == offsetof(gfx::GpuPsx, lights), "y con los mismos campos", std::to_string(vectors));
}

}  // namespace

int main() {
    testNames();
    testLimits();
    testResolution();
    testSettings();
    testColors();
    testAir();
    testVolumes();
    testPresets();
    testShaders();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
