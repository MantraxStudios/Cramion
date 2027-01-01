// Pruebas de la salida de imagen (consola, sin GPU): el lector de LUT .cube,
// la eleccion del formato y el espacio de color de la swapchain (SDR, HDR10,
// scRGB y la vuelta a SDR), las curvas PQ, la eleccion de la baja latencia
// (Reflex, Anti-Lag 2, present_wait), la medida de la latencia y la LUT en el
// componente PostProcessing (guardar, leer y mezclar volumenes). RM2: el mapa
// de ganancia por canal de la salida HDR, la cache de LUT y los tiempos de
// Reflex (tope de FPS, latencia del PC); y que los shaders sigan con las
// formulas que repite DisplayOutput.cpp. Devuelve 0 si todo va.

#include "CramionCore/ecs/Components.h"
#include "CramionCore/ecs/SceneSerializer.h"
#include "CramionCore/ecs/World.h"

#include <CramionFX/vk/CubeLut.h>
#include <CramionFX/vk/DisplayOutputVk.h>
#include <CramionFX/vk/GpuTypes.h>
#include <CramionFX/vk/GraphicsSettings.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

using namespace cramion;
using gfx::HdrOutput;
using gfx::LatencyBackend;
using gfx::LowLatencyMode;
using gfx::OutputEncoding;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what, const std::string& detail = {}) {
    ++checks;
    std::printf("  %s %s%s%s\n", condition ? "OK   " : "FALLO", what, condition || detail.empty() ? "" : "  -> ",
                condition ? "" : detail.c_str());
    if (!condition) ++failures;
}

bool approx(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }
bool approxV(const core::Vec3& a, const core::Vec3& b, float eps = 1e-3f) {
    return approx(a.x, b.x, eps) && approx(a.y, b.y, eps) && approx(a.z, b.z, eps);
}

std::string vec(const core::Vec3& v) {
    char buffer[96];
    std::snprintf(buffer, sizeof(buffer), "(%.4f, %.4f, %.4f)", v.x, v.y, v.z);
    return buffer;
}

void testCubeParser() {
    std::printf("LUT .cube\n");
    // Cubo 2x2x2 que invierte los colores (rojo el que cambia mas deprisa).
    const char* invert = R"(# Resolve
TITLE "Invertir"
LUT_3D_SIZE 2
DOMAIN_MIN 0 0 0
DOMAIN_MAX 1 1 1
1 1 1
0 1 1
1 0 1
0 0 1
1 1 0
0 1 0
1 0 0
0 0 0
)";
    gfx::CubeLut lut;
    std::string error;
    const bool ok = gfx::parseCubeLut(invert, lut, error);
    check(ok && lut.valid() && lut.size == 2 && lut.title == "Invertir", "lee un cubo 2^3 con titulo y dominio", error);
    check(approxV(lut.at(1, 0, 0), {0, 1, 1}) && approxV(lut.at(0, 1, 0), {1, 0, 1}) && approxV(lut.at(0, 0, 1), {1, 1, 0}),
          "el rojo es el indice que cambia mas deprisa (orden de Adobe)");
    const core::Vec3 mid = gfx::sampleCubeLut(lut, {0.25f, 0.5f, 0.75f});
    check(approxV(mid, {0.75f, 0.5f, 0.25f}), "interpolacion trilineal (invertir 0.25/0.5/0.75)", vec(mid));

    // Identidad de 33 (la que exporta Resolve) por texto, con CRLF y BOM.
    std::string text = "\xEF\xBB\xBF" "LUT_3D_SIZE 5\r\n";
    for (int b = 0; b < 5; ++b)
        for (int g = 0; g < 5; ++g)
            for (int r = 0; r < 5; ++r) {
                char line[64];
                std::snprintf(line, sizeof(line), "%.6f %.6f %.6f\r\n", r / 4.0, g / 4.0, b / 4.0);
                text += line;
            }
    gfx::CubeLut identity;
    check(gfx::parseCubeLut(text, identity, error) && identity.size == 5, "BOM, CRLF y LUT_3D_SIZE 5", error);
    const core::Vec3 c{0.13f, 0.62f, 0.91f};
    check(approxV(gfx::sampleCubeLut(identity, c), c), "la identidad deja el color igual", vec(gfx::sampleCubeLut(identity, c)));
    check(approxV(gfx::sampleCubeLut(identity, {-1.0f, 2.0f, 0.5f}), {0.0f, 1.0f, 0.5f}), "fuera del dominio se recorta");
    const gfx::CubeLut made = gfx::makeIdentityCubeLut(17);
    check(made.valid() && approxV(gfx::sampleCubeLut(made, c), c), "makeIdentityCubeLut(17)");

    // Dominio distinto de 0..1 (LUT para log): DOMAIN_MAX 2.
    const char* domain = "LUT_3D_SIZE 2\nDOMAIN_MAX 2 2 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
    gfx::CubeLut wide;
    check(gfx::parseCubeLut(domain, wide, error) && approxV(gfx::sampleCubeLut(wide, {1.0f, 1.0f, 1.0f}), {0.5f, 0.5f, 0.5f}),
          "DOMAIN_MAX 2: el 1 cae en la mitad del cubo", error);
    const char* range = "LUT_3D_INPUT_RANGE 0 4\nLUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n";
    gfx::CubeLut ranged;
    check(gfx::parseCubeLut(range, ranged, error) && approx(ranged.domain_max.x, 4.0f), "LUT_3D_INPUT_RANGE (Resolve)", error);

    // 1D -> 3D: cada canal por su curva (aqui, cuadrado).
    const char* one_d = "LUT_1D_SIZE 3\n0 0 0\n0.25 0.25 0.25\n1 1 1\n";
    gfx::CubeLut curve;
    const bool curve_ok = gfx::parseCubeLut(one_d, curve, error);
    const core::Vec3 half = curve_ok ? gfx::sampleCubeLut(curve, {0.5f, 0.0f, 1.0f}) : core::Vec3{};
    check(curve_ok && curve.size == gfx::kCubeLutFrom1DSize && approxV(half, {0.25f, 0.0f, 1.0f}, 2e-3f),
          "LUT_1D_SIZE se convierte a un cubo", error + " " + vec(half));

    // Errores (con su linea).
    gfx::CubeLut untouched = lut;
    check(!gfx::parseCubeLut("LUT_3D_SIZE 2\n0 0 0\n", untouched, error) && error.find("8") != std::string::npos &&
              untouched.size == 2 && untouched.title == "Invertir",
          "faltan valores: error y la LUT de antes sin tocar", error);
    check(!gfx::parseCubeLut("0 0 0\n", untouched, error) && error.find("linea 1") != std::string::npos,
          "datos antes del tamano", error);
    check(!gfx::parseCubeLut("LUT_3D_SIZE 2\n0 0 x\n", untouched, error) && error.find("linea 2") != std::string::npos,
          "numero no valido con su linea", error);
    check(!gfx::parseCubeLut("LUT_3D_SIZE 1\n", untouched, error), "LUT_3D_SIZE 1 no vale", error);
    check(!gfx::parseCubeLut("LUT_3D_SIZE 300\n", untouched, error), "LUT_3D_SIZE 300 no vale (maximo 256)", error);
    check(!gfx::parseCubeLut("TITLE \"vacia\"\n", untouched, error), "sin tamano", error);
    check(!gfx::parseCubeLut("LUT_3D_SIZE 2\nDOMAIN_MIN 1 1 1\nDOMAIN_MAX 1 1 1\n", untouched, error),
          "dominio vacio", error);
    check(gfx::parseCubeLut("LUT_3D_SIZE 2\nLUT_IN_VIDEO_RANGE\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n",
                            untouched, error),
          "palabras clave desconocidas se ignoran", error);

    // A half float para la textura 3D.
    const std::vector<std::uint16_t> half_rgba = gfx::cubeLutToHalfRgba(lut);
    check(half_rgba.size() == 8 * 4 && half_rgba[0] == 0x3C00 && half_rgba[3] == 0x3C00 && half_rgba[7 * 4] == 0,
          "texels RGBA en half float (1.0 = 0x3C00)");

    // Desde un archivo.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cramion_output_tests";
    std::filesystem::create_directories(dir);
    {
        std::ofstream out(dir / "invertir.cube", std::ios::binary);
        out << invert;
    }
    gfx::CubeLut loaded;
    check(gfx::loadCubeLut(dir / "invertir.cube", loaded, error) && loaded.size == 2, "loadCubeLut desde un archivo", error);
    check(!gfx::loadCubeLut(dir / "no_existe.cube", loaded, error), "archivo que no existe", error);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void testFormatChoice() {
    std::printf("Formato y espacio de color de la swapchain\n");
    using F = vk::Format;
    using C = vk::ColorSpaceKHR;
    const std::vector<vk::SurfaceFormatKHR> sdr_only = {{F::eB8G8R8A8Srgb, C::eSrgbNonlinear},
                                                        {F::eB8G8R8A8Unorm, C::eSrgbNonlinear}};
    const std::vector<vk::SurfaceFormatKHR> hdr_screen = {
        {F::eB8G8R8A8Unorm, C::eSrgbNonlinear},
        {F::eA2B10G10R10UnormPack32, C::eSrgbNonlinear},
        {F::eA2B10G10R10UnormPack32, C::eHdr10St2084EXT},
        {F::eR16G16B16A16Sfloat, C::eExtendedSrgbLinearEXT}};
    const std::vector<vk::SurfaceFormatKHR> scrgb_only = {{F::eR8G8B8A8Unorm, C::eSrgbNonlinear},
                                                          {F::eR16G16B16A16Sfloat, C::eExtendedSrgbLinearEXT}};

    gfx::SurfaceFormatChoice c = gfx::chooseOutputFormat(sdr_only, HdrOutput::Off, true);
    check(c.surface.format == F::eB8G8R8A8Unorm && c.encoding == OutputEncoding::Sdr && c.ui_format == F::eB8G8R8A8Unorm &&
              !c.hdr_fell_back,
          "SDR: el UNORM de siempre (no el _SRGB)");
    c = gfx::chooseOutputFormat(hdr_screen, HdrOutput::Off, true);
    check(c.encoding == OutputEncoding::Sdr && c.surface.format == F::eB8G8R8A8Unorm &&
              c.surface.colorSpace == C::eSrgbNonlinear,
          "apagado: SDR aunque la pantalla de HDR (como antes)");
    c = gfx::chooseOutputFormat(hdr_screen, HdrOutput::Auto, true);
    check(c.encoding == OutputEncoding::Hdr10Pq && c.surface.format == F::eA2B10G10R10UnormPack32 &&
              c.surface.colorSpace == C::eHdr10St2084EXT && c.ui_format == F::eB8G8R8A8Unorm,
          "automatico: HDR10 (PQ) con la UI en el UNORM de 8 bits");
    c = gfx::chooseOutputFormat(hdr_screen, HdrOutput::ScRgb, true);
    check(c.encoding == OutputEncoding::ScRgbLinear && c.surface.format == F::eR16G16B16A16Sfloat &&
              c.surface.colorSpace == C::eExtendedSrgbLinearEXT,
          "scRGB pedido: RGBA16F lineal");
    c = gfx::chooseOutputFormat(scrgb_only, HdrOutput::Auto, true);
    check(c.encoding == OutputEncoding::ScRgbLinear && c.ui_format == F::eR8G8B8A8Unorm,
          "automatico sin HDR10: scRGB (UI en el RGBA8 de la pantalla)");
    c = gfx::chooseOutputFormat(scrgb_only, HdrOutput::Hdr10, true);
    check(c.encoding == OutputEncoding::Sdr && c.hdr_fell_back && c.surface.format == F::eR8G8B8A8Unorm,
          "HDR10 pedido sin HDR10: vuelve a SDR y lo dice");
    c = gfx::chooseOutputFormat(hdr_screen, HdrOutput::Auto, false);
    check(c.encoding == OutputEncoding::Sdr && c.hdr_fell_back, "sin VK_EXT_swapchain_colorspace: SDR");
    c = gfx::chooseOutputFormat(sdr_only, HdrOutput::Auto, true);
    check(c.encoding == OutputEncoding::Sdr && c.hdr_fell_back && c.surface.format == F::eB8G8R8A8Unorm,
          "pantalla SDR: SDR");
    bool threw = false;
    try {
        (void)gfx::chooseOutputFormat({}, HdrOutput::Off, true);
    } catch (const std::exception&) {
        threw = true;
    }
    check(threw, "sin formatos: error (como antes)");
    // El mismo formato de UI con y sin HDR: los pipelines de ImGui no cambian.
    const gfx::SurfaceFormatChoice off = gfx::chooseOutputFormat(hdr_screen, HdrOutput::Off, true);
    const gfx::SurfaceFormatChoice on = gfx::chooseOutputFormat(hdr_screen, HdrOutput::Auto, true);
    check(off.ui_format == on.ui_format, "el formato de la UI no cambia al encender el HDR");
    // (Revision) Con la extension la lista trae los HDR (aqui delante): el
    // ultimo recurso SDR tiene que seguir en sRGB no lineal.
    const std::vector<vk::SurfaceFormatKHR> odd = {{F::eR16G16B16A16Sfloat, C::eExtendedSrgbLinearEXT},
                                                   {F::eB8G8R8A8Srgb, C::eSrgbNonlinear}};
    c = gfx::chooseOutputFormat(odd, HdrOutput::Off, true);
    check(c.surface.colorSpace == C::eSrgbNonlinear && c.surface.format == F::eB8G8R8A8Srgb,
          "ultimo recurso SDR: el primero en sRGB, no uno HDR");

    std::printf("Curvas HDR\n");
    check(approx(gfx::pqEncode(0.0f), 0.0f, 1e-4f) && approx(gfx::pqEncode(10000.0f), 1.0f, 1e-4f), "PQ: 0 y 10000 nits");
    check(approx(gfx::pqEncode(100.0f), 0.5081f, 2e-3f), "PQ: 100 nits = 0.508 (ST 2084)",
          std::to_string(gfx::pqEncode(100.0f)));
    check(approx(gfx::pqEncode(1000.0f), 0.7518f, 2e-3f), "PQ: 1000 nits = 0.752", std::to_string(gfx::pqEncode(1000.0f)));
    bool round_trip = true;
    for (float nits : {0.5f, 80.0f, 203.0f, 600.0f, 4000.0f}) {
        round_trip = round_trip && std::fabs(gfx::pqDecode(gfx::pqEncode(nits)) - nits) <= nits * 2e-3f;
    }
    check(round_trip, "PQ ida y vuelta");
    check(approx(gfx::clampPaperWhite(20.0f), 80.0f) && approx(gfx::clampPaperWhite(900.0f), 500.0f) &&
              approx(gfx::clampPaperWhite(NAN), 200.0f),
          "brillo de papel entre 80 y 500 nits");
    check(approx(gfx::clampMaxNits(100.0f, 300.0f), 300.0f) && approx(gfx::clampMaxNits(20000.0f, 200.0f), 10000.0f),
          "nits maximos entre el papel y 10000");
    const gfx::GraphicsSettings defaults{};
    check(defaults.hdr_output == HdrOutput::Off && defaults.low_latency == LowLatencyMode::Off,
          "por defecto: SDR y sin baja latencia (como siempre)");
}

void testLatency() {
    std::printf("Baja latencia\n");
    gfx::OutputExtensions none{};
    gfx::OutputExtensions wait{};
    wait.present_id = true;
    wait.present_wait = true;
    gfx::OutputExtensions nvidia = wait;
    nvidia.nv_low_latency2 = true;
    gfx::OutputExtensions amd = wait;
    amd.amd_anti_lag = true;
    gfx::OutputExtensions nv_without_id{};
    nv_without_id.nv_low_latency2 = true;

    check(gfx::chooseLatencyBackend(LowLatencyMode::Off, nvidia) == LatencyBackend::None, "apagada: nada");
    check(gfx::chooseLatencyBackend(LowLatencyMode::On, none) == LatencyBackend::None,
          "sin extensiones: nada (igual que ahora)");
    check(gfx::chooseLatencyBackend(LowLatencyMode::On, wait) == LatencyBackend::PresentWait, "present_wait");
    check(gfx::chooseLatencyBackend(LowLatencyMode::Boost, nvidia) == LatencyBackend::Reflex, "NVIDIA: Reflex");
    check(gfx::chooseLatencyBackend(LowLatencyMode::On, amd) == LatencyBackend::AntiLag, "AMD: Anti-Lag 2");
    check(gfx::chooseLatencyBackend(LowLatencyMode::On, nv_without_id) == LatencyBackend::None,
          "Reflex sin present_id: no (las marcas lo necesitan)");

    check(gfx::presentWaitTarget(LowLatencyMode::Off, 10) == 0, "apagada: no espera");
    check(gfx::presentWaitTarget(LowLatencyMode::On, 10) == 8, "activada: uno en cola (espera al 8 antes del 10)");
    check(gfx::presentWaitTarget(LowLatencyMode::Boost, 10) == 9, "boost: espera al anterior");
    check(gfx::presentWaitTarget(LowLatencyMode::On, 2) == 0 && gfx::presentWaitTarget(LowLatencyMode::Boost, 1) == 0,
          "los primeros frames no esperan");

    gfx::LatencyMeter meter;
    const auto t0 = gfx::LatencyMeter::Clock::now();
    meter.frameStarted(1, t0);
    meter.frameStarted(2, t0 + std::chrono::milliseconds(10));
    check(meter.frameFinished(1, t0 + std::chrono::milliseconds(30)) && approx(meter.lastMs(), 30.0f, 0.5f),
          "latencia de un frame (30 ms)");
    check(meter.frameFinished(2, t0 + std::chrono::milliseconds(30)) && approx(meter.averageMs(), 25.0f, 0.5f),
          "media de dos (30 y 20 ms)");
    check(!meter.frameFinished(2, t0 + std::chrono::milliseconds(40)), "un frame no cuenta dos veces");
    check(!meter.frameFinished(99, t0), "un id sin comienzo no cuenta");
    meter.addSample(5.0f);
    check(meter.samples() == 3 && approx(meter.averageMs(), 55.0f / 3.0f, 0.5f), "muestras de Reflex");
    for (int i = 0; i < 200; ++i) meter.addSample(10.0f);
    check(meter.samples() == gfx::LatencyMeter::kWindow && approx(meter.averageMs(), 10.0f, 1e-3f),
          "ventana de las ultimas 64 muestras");
    meter.reset();
    check(meter.samples() == 0 && meter.averageMs() == 0.0f, "reinicio");
    check(std::string(gfx::latencyBackendName(LatencyBackend::Reflex)) == "Reflex" &&
              std::string(gfx::lowLatencyModeName(LowLatencyMode::Boost)) == "activado+boost",
          "nombres para el log");
}

void testComponent() {
    std::printf("LUT en el componente PostProcessing\n");
    // Ajustes del composite: los dos vec4 nuevos van al final (std140).
    check(sizeof(gfx::GpuCompositeSettings) == 16 * 16 && offsetof(gfx::GpuCompositeSettings, lut_max) == 14 * 16 &&
              offsetof(gfx::GpuCompositeSettings, rain) == 15 * 16,
          "GpuCompositeSettings = 16 vec4 (13 de antes + LUT + lluvia en la lente)");
    check(sizeof(gfx::GpuHdrOutputPush) == 32 && sizeof(gfx::GpuHdrOutputPush) <= 128,
          "push de la salida HDR: 32 bytes (dentro de 128)");

    ecs::World world;
    ecs::Entity e = world.create("Volumen");
    auto& post = e.add<ecs::PostProcessing>();
    post.settings.color_lut = "LUTs/Calido.cube";
    post.settings.color_lut_intensity = 0.6f;
    const std::string text = ecs::serializeWorld(world);
    ecs::World loaded;
    const bool ok = ecs::deserializeWorld(loaded, text);
    const ecs::Entity again = loaded.findByName("Volumen");
    const ecs::PostProcessing* read = ok && again.valid() ? again.tryGet<ecs::PostProcessing>() : nullptr;
    check(read != nullptr && read->settings.color_lut == "LUTs/Calido.cube" && approx(read->settings.color_lut_intensity, 0.6f),
          "se guarda y se lee la ruta y la intensidad");

    // Una escena de antes (sin las claves): sin LUT.
    nlohmann::json old = nlohmann::json::parse(text);
    const std::function<void(nlohmann::json&)> strip = [&](nlohmann::json& j) {
        if (j.is_object()) {
            j.erase("color_lut");
            j.erase("color_lut_intensity");
            for (auto& [key, value] : j.items()) strip(value);
        } else if (j.is_array()) {
            for (auto& value : j) strip(value);
        }
    };
    strip(old);
    const std::string old_text = old.dump();
    ecs::World legacy;
    const bool legacy_ok = old_text.find("color_lut") == std::string::npos && ecs::deserializeWorld(legacy, old_text);
    const ecs::Entity legacy_e = legacy.findByName("Volumen");
    const ecs::PostProcessing* legacy_post = legacy_ok && legacy_e.valid() ? legacy_e.tryGet<ecs::PostProcessing>() : nullptr;
    check(legacy_post != nullptr && legacy_post->settings.color_lut.empty() &&
              approx(legacy_post->settings.color_lut_intensity, 1.0f),
          "escena de antes: sin LUT");

    // Mezcla de volumenes: de nada a una LUT la intensidad sube desde 0.
    gfx::PostProcessSettings base{};
    gfx::PostProcessSettings with{};
    with.color_lut = "a.cube";
    with.color_lut_intensity = 0.8f;
    gfx::PostProcessSettings blended = base;
    ecs::blendPostProcess(blended, with, 0.25f, ecs::kPostAll);
    check(blended.color_lut == "a.cube" && approx(blended.color_lut_intensity, 0.2f),
          "sin LUT -> LUT: la ruta ya y la intensidad sube (0.25 -> 0.2)");
    blended = with;
    ecs::blendPostProcess(blended, base, 0.75f, ecs::kPostAll);
    check(blended.color_lut == "a.cube" && approx(blended.color_lut_intensity, 0.2f),
          "LUT -> sin LUT: se queda la ruta y la intensidad baja");
    gfx::PostProcessSettings other_lut{};
    other_lut.color_lut = "b.cube";
    blended = with;
    ecs::blendPostProcess(blended, other_lut, 0.4f, ecs::kPostAll);
    const bool before_half = blended.color_lut == "a.cube";
    blended = with;
    ecs::blendPostProcess(blended, other_lut, 0.6f, ecs::kPostAll);
    check(before_half && blended.color_lut == "b.cube", "entre dos LUT la ruta cambia a mitad");
    // (Revision) Sin salto al cambiar: la primera baja a 0 y la otra sube desde 0.
    blended = with;
    ecs::blendPostProcess(blended, other_lut, 0.25f, ecs::kPostAll);
    const float a_quarter = blended.color_lut_intensity;
    blended = with;
    ecs::blendPostProcess(blended, other_lut, 0.4999f, ecs::kPostAll);
    const float a_half = blended.color_lut_intensity;
    blended = with;
    ecs::blendPostProcess(blended, other_lut, 0.5f, ecs::kPostAll);
    const float b_half = blended.color_lut_intensity;
    blended = with;
    ecs::blendPostProcess(blended, other_lut, 1.0f, ecs::kPostAll);
    check(approx(a_quarter, 0.4f) && a_half < 0.01f && b_half < 0.01f && approx(blended.color_lut_intensity, 1.0f),
          "entre dos LUT: la intensidad pasa por 0 en el cambio (0.4, ~0, ~0, 1)",
          std::to_string(a_quarter) + " " + std::to_string(a_half) + " " + std::to_string(b_half) + " " +
              std::to_string(blended.color_lut_intensity));
    blended = with;
    ecs::blendPostProcess(blended, with, 0.5f, ecs::kPostAll);
    check(blended.color_lut == "a.cube" && approx(blended.color_lut_intensity, 0.8f), "la misma LUT en los dos: sin bajar");
    blended = base;
    ecs::blendPostProcess(blended, with, 1.0f, ecs::kPostBloom);
    check(blended.color_lut.empty(), "un volumen local que no sobrescribe la gradacion no la cambia");
}

// --- RM2: mapa de ganancia por canal (los calculos de composite.frag con
// CRAMION_HDR_GAIN), con tonemappers de prueba por canal ---
float toneClamp(float x) { return std::clamp(x, 0.0f, 1.0f); }
float toneReinhard(float x) { return x / (1.0f + x); }
// Khronos PBR Neutral en un canal gris (los tres iguales), como composite.frag.
float toneNeutralGrey(float x) {
    const float start = 0.8f - 0.04f;
    const float offset = x < 0.08f ? x - 6.25f * x * x : 0.04f;
    float c = x - offset;
    if (c < start) return std::clamp(c, 0.0f, 1.0f);
    const float d = 1.0f - start;
    return std::clamp(1.0f - d * d / (c + d - start), 0.0f, 1.0f);
}

// Un canal gris (los tres iguales): SDR x ganancia.
float hdrOut(float (*tone)(float), float x, float peak) {
    const float sdr = tone(x);
    const float extended = tone(x / peak) * peak;
    return sdr * gfx::hdrGain({sdr, sdr, sdr}, {extended, extended, extended}, peak)[0];
}

using Rgb = std::array<float, 3>;
bool approxRgb(const Rgb& a, const Rgb& b, float eps = 1e-3f) {
    return approx(a[0], b[0], eps) && approx(a[1], b[1], eps) && approx(a[2], b[2], eps);
}
std::string rgb(const Rgb& v) { return vec(core::Vec3{v[0], v[1], v[2]}); }
// Un color con el recorte (sin tono) como tonemapper: sdr = T(x), extended = peak * T(x / peak).
void clampTone(const Rgb& x, float peak, Rgb& sdr, Rgb& extended) {
    for (int i = 0; i < 3; ++i) {
        sdr[i] = toneClamp(x[i]);
        extended[i] = toneClamp(x[i] / peak) * peak;
    }
}

void testHdrGain() {
    std::printf("Salida HDR: mapa de ganancia por canal\n");
    check(approx(gfx::hdrPeakRatio(1000.0f, 200.0f), 5.0f) && approx(gfx::hdrPeakRatio(100.0f, 200.0f), 1.0f) &&
              approx(gfx::hdrPeakRatio(std::nanf(""), 200.0f), 5.0f),
          "pico = max_nits / papel (>= 1; NaN = 1000 nits)");
    check(gfx::hdrShoulderWeight(0.4f) == 0.0f && gfx::hdrShoulderWeight(0.95f) == 1.0f &&
              gfx::hdrShoulderWeight(0.6f) > 0.0f && gfx::hdrShoulderWeight(0.6f) < gfx::hdrShoulderWeight(0.8f),
          "hombro: 0 en medios tonos, 1 en el blanco del SDR, creciente");
    const Rgb mid = gfx::hdrGain({0.3f, 0.2f, 0.1f}, {0.31f, 0.21f, 0.11f}, 5.0f, 1.3f, 0.4f);
    const Rgb black = gfx::hdrGain({0.0f, 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f}, 5.0f);
    check(approxRgb(mid, {1.0f, 1.0f, 1.0f}, 1e-6f) && approxRgb(black, {1.0f, 1.0f, 1.0f}, 1e-6f),
          "medios tonos y negro: ganancia 1 (la imagen SDR no cambia), tambien con saturacion y viveza",
          rgb(mid) + " " + rgb(black));
    // Sin tono (recorte): con la gradacion neutra el HDR es el valor de la escena hasta el pico.
    check(approx(hdrOut(toneClamp, 3.0f, 5.0f), 3.0f) && approx(hdrOut(toneClamp, 12.0f, 5.0f), 5.0f) &&
              approx(hdrOut(toneClamp, 0.5f, 5.0f), 0.5f),
          "recorte: 3 -> 3, 12 -> 5 (el pico), 0.5 -> 0.5");
    bool monotonic = true;
    bool bounded = true;
    for (float (*tone)(float) : {toneClamp, toneReinhard, toneNeutralGrey}) {
        float last = 0.0f;
        for (float x = 0.0f; x < 200.0f; x = x * 1.15f + 0.01f) {
            const float y = hdrOut(tone, x, 5.0f);
            if (y + 1e-4f < last) monotonic = false;
            if (y > 5.0f + 1e-4f || y + 1e-5f < tone(x)) bounded = false;
            last = y;
        }
    }
    check(monotonic, "el resultado sube con la luz de la escena (sin inversiones) en los tres tonos");
    check(bounded, "nunca por debajo del SDR ni por encima del pico");
    check(hdrOut(toneNeutralGrey, 100.0f, 5.0f) > 4.0f && hdrOut(toneReinhard, 1000.0f, 5.0f) > 4.0f,
          "lo muy brillante llega cerca del pico (Neutral y Reinhard)");
    check(approx(hdrOut(toneNeutralGrey, 0.5f, 5.0f), toneNeutralGrey(0.5f)), "Neutral: los medios tonos, igual que en SDR");

    // Por canal: una luz roja muy fuerte sube el rojo; el verde y el azul, en
    // medios tonos, no cambian (antes la ganancia era una sola, la del canal alto).
    Rgb sdr{};
    Rgb extended{};
    clampTone({20.0f, 0.05f, 0.02f}, 5.0f, sdr, extended);
    const Rgb red = gfx::hdrGain(sdr, extended, 5.0f);
    check(approxRgb(red, {5.0f, 1.0f, 1.0f}), "por canal: (20, 0.05, 0.02) con recorte -> ganancia (5, 1, 1)", rgb(red));
    // Look en blanco y negro (saturacion 0): la misma ganancia en los tres (no salen luces de color).
    const Rgb grey = gfx::hdrGain(sdr, extended, 5.0f, 0.0f);
    check(approx(grey[0], grey[1]) && approx(grey[1], grey[2]) && grey[0] > 1.5f && grey[0] <= 5.0f,
          "saturacion 0: ganancia igual en los tres canales (el blanco y negro sigue en blanco y negro)", rgb(grey));
    // Daltonismo a fuerza completa: una ganancia comun (la de la luminancia).
    const Rgb cb = gfx::hdrGain(sdr, extended, 5.0f, 1.0f, 0.0f, 1.0f);
    const Rgb cb_half = gfx::hdrGain(sdr, extended, 5.0f, 1.0f, 0.0f, 0.5f);
    check(approx(cb[0], cb[1]) && approx(cb[1], cb[2]) && cb[0] > 1.0f && approx(cb_half[1], (cb[1] + red[1]) * 0.5f),
          "daltonismo: ganancia comun (a media fuerza, a medio camino)", rgb(cb) + " " + rgb(cb_half));
    // El HDR es la imagen SDR mas brillante (todo x2): la saturacion y la
    // viveza no cambian esa ganancia uniforme.
    const Rgb base{0.96f, 0.48f, 0.24f};
    const Rgb twice{1.92f, 0.96f, 0.48f};
    const Rgb graded = gfx::hdrGain(base, twice, 5.0f, 0.7f, 0.5f);
    check(approxRgb(gfx::hdrGain(base, twice, 5.0f), {2.0f, 2.0f, 2.0f}) && approxRgb(graded, {2.0f, 2.0f, 2.0f}),
          "ganancia uniforme: igual con saturacion 0.7 y viveza 0.5", rgb(graded));
    // Saturacion alta: el SDR se recorta en 1 y el HDR no (hasta el pico):
    // SDR gradado x ganancia = el tono HDR con la misma gradacion.
    const Rgb sat = gfx::hdrGain(base, twice, 5.0f, 1.3f);
    check(sat[0] > 2.0f && sat[0] <= 5.0f && approx(sat[1], 2.0f) && approx(sat[2], 2.0f),
          "saturacion 1.3: el canal que el SDR recorta en 1 gana mas (sigue en HDR)", rgb(sat));
    // Entradas raras: siempre 0..pico y finitas.
    bool sane = true;
    const float nan = std::nanf("");
    const float inf = std::numeric_limits<float>::infinity();
    for (const Rgb& e : {Rgb{nan, inf, 2.0f}, Rgb{-1.0f, 0.0f, 50.0f}, Rgb{1.0f, 1.0f, 1.0f}}) {
        for (float s : {0.0f, 1.0f, 2.0f}) {
            for (float v : {-1.0f, 0.0f, 1.0f}) {
                const Rgb g = gfx::hdrGain({1.0f, 0.9f, 0.0f}, e, 5.0f, s, v, 0.3f);
                for (float c : g) sane = sane && std::isfinite(c) && c >= 0.0f && c <= 5.0f;
            }
        }
    }
    const Rgb nan_peak = gfx::hdrGain({1.0f, 1.0f, 1.0f}, {3.0f, 3.0f, 3.0f}, nan);
    check(sane && approxRgb(nan_peak, {1.0f, 1.0f, 1.0f}), "NaN, infinito o negativos: ganancia finita entre 0 y el pico");
    // Mascara de lo dibujado tras la composicion.
    check(gfx::hdrUiCover(0.0f) == 0.0f && gfx::hdrUiCover(1.0f / 255.0f) == 0.0f &&
              gfx::hdrUiCover(2.0f / 255.0f) == 1.0f && approx(gfx::hdrUiCover(1.5f / 255.0f), 0.5f),
          "mascara de UI: 1/255 de margen (el ruido), 2/255 ya tapa");
    check(sizeof(gfx::GpuHdrGainPush) == 16, "push del mapa de ganancia: 16 bytes");
}

void testLutCache() {
    std::printf("Cache de LUT del renderizador\n");
    using S = gfx::LutCacheEntryState;
    std::vector<S> e = {S{true, false, 1}, S{false, false, 5}, S{false, false, 3}};
    check(gfx::lutCacheVictim(e, 5) == -1, "con sitio no se suelta ninguna");
    check(gfx::lutCacheVictim(e, 2) == 2, "llena: la menos usada que no este fijada");
    e[2].pinned = true;
    check(gfx::lutCacheVictim(e, 2) == 1, "la fijada (enlazada en un hueco) no se suelta");
    e[1].pinned = true;
    check(gfx::lutCacheVictim(e, 2) == -1, "todas fijadas: ninguna (crece hasta que se suelten)");
    e[1].pinned = false;
    e[1].stale = true;
    check(gfx::lutCacheVictim(e, 10) == 1, "el archivo cambio: se suelta aunque haya sitio");
    e[1].pinned = true;
    check(gfx::lutCacheVictim(e, 10) == -1, "vieja pero aun enlazada: se espera");
}

void testReflex() {
    std::printf("Reflex / Anti-Lag 2: tope de FPS y latencia del PC\n");
    check(gfx::reflexMinimumIntervalUs(60.0f) == 16667 && gfx::reflexMinimumIntervalUs(144.0f) == 6944 &&
              gfx::reflexMinimumIntervalUs(0.0f) == 0 && gfx::reflexMinimumIntervalUs(std::nanf("")) == 0 &&
              gfx::reflexMinimumIntervalUs(5000.0f) == 0,
          "intervalo minimo de Reflex (60 -> 16667 us, sin tope -> 0)");
    check(gfx::antiLagMaxFps(59.6f) == 60 && gfx::antiLagMaxFps(0.0f) == 0 && gfx::antiLagMaxFps(-3.0f) == 0,
          "maxFPS de Anti-Lag 2");
    check(gfx::latencyBackendCapsFps(LatencyBackend::Reflex, 60.0f) &&
              gfx::latencyBackendCapsFps(LatencyBackend::AntiLag, 144.0f) &&
              !gfx::latencyBackendCapsFps(LatencyBackend::Reflex, 0.0f) &&
              !gfx::latencyBackendCapsFps(LatencyBackend::Reflex, 5000.0f) &&
              !gfx::latencyBackendCapsFps(LatencyBackend::PresentWait, 60.0f) &&
              !gfx::latencyBackendCapsFps(LatencyBackend::None, 60.0f),
          "el tope de FPS lo aplica el driver solo con Reflex o Anti-Lag 2 y un tope valido");
    check(!gfx::GraphicsSettings{}.latency_flash, "el indicador de latencia de Reflex, apagado por defecto");
    gfx::ReflexFrameTimes t{};
    t.present_id = 7;
    t.input_sample = 1000;
    t.sim_start = 900;
    t.sim_end = 3000;
    t.render_submit_start = 3100;
    t.render_submit_end = 4100;
    t.present_start = 4200;
    t.present_end = 4500;
    t.driver_start = 3200;
    t.driver_end = 4300;
    t.os_queue_start = 4400;
    t.os_queue_end = 6000;
    t.gpu_render_start = 6000;
    t.gpu_render_end = 13000;
    gfx::LatencyBreakdown b{};
    const bool ok = gfx::reflexBreakdown(t, b);
    check(ok && approx(b.pc_latency_ms, 12.0f) && approx(b.simulation_ms, 2.1f) && approx(b.render_submit_ms, 1.0f) &&
              approx(b.present_ms, 0.3f) && approx(b.driver_ms, 1.1f) && approx(b.os_queue_ms, 1.6f) &&
              approx(b.gpu_ms, 7.0f),
          "latencia del PC: de la entrada al final de la GPU, y por partes",
          std::to_string(b.pc_latency_ms) + " " + std::to_string(b.gpu_ms));
    gfx::ReflexFrameTimes no_input = t;
    no_input.input_sample = 0;
    check(gfx::reflexBreakdown(no_input, b) && approx(b.pc_latency_ms, 12.1f),
          "sin marca de entrada: desde el inicio de la simulacion");
    // (Revision) Antes un frame sin el final en la GPU contaba hasta la
    // presentacion (3,6 ms en vez de 12): los ultimos de cada consulta siguen
    // en vuelo y bajaban la media.
    gfx::ReflexFrameTimes in_flight = t;
    in_flight.gpu_render_end = 0;
    check(!gfx::reflexBreakdown(in_flight, b), "sin el final en la GPU (aun en vuelo): no es una muestra");
    gfx::ReflexFrameTimes light_gpu = t;
    light_gpu.gpu_render_start = 2000;
    light_gpu.gpu_render_end = 4000;  // la GPU acaba antes que la presentacion
    check(gfx::reflexBreakdown(light_gpu, b) && approx(b.pc_latency_ms, 3.5f) && approx(b.gpu_ms, 2.0f),
          "GPU antes que la presentacion: hasta el final de la presentacion");
    gfx::ReflexFrameTimes broken = t;
    broken.sim_start = 0;
    broken.input_sample = 0;
    check(!gfx::reflexBreakdown(broken, b), "sin inicio: no es una muestra");
    broken = t;
    broken.gpu_render_end = 3'000'000;
    check(!gfx::reflexBreakdown(broken, b), "mas de 2 s: no es una muestra");
    gfx::LatencyBreakdown avg{};
    gfx::LatencyBreakdown s1{};
    s1.pc_latency_ms = 20.0f;
    s1.samples = 1;
    gfx::accumulateBreakdown(avg, s1);
    gfx::LatencyBreakdown s2 = s1;
    s2.pc_latency_ms = 28.0f;
    gfx::accumulateBreakdown(avg, s2);
    check(avg.samples == 2 && approx(avg.pc_latency_ms, 21.0f), "media movil (1/8 por muestra)");
    gfx::LatencyBreakdown empty{};
    gfx::accumulateBreakdown(avg, empty);
    check(avg.samples == 2, "una muestra vacia no cuenta");

    // (Revision) Una consulta de Reflex como la del renderizador
    // (latencyAfterPresent): la lista en cualquier orden, sin los ya medidos
    // y sin el que aun esta en la GPU, que se mide en la consulta siguiente.
    const auto frame = [&](std::uint64_t id, std::uint64_t gpu_end) {
        gfx::ReflexFrameTimes f = t;
        f.present_id = id;
        f.gpu_render_end = gpu_end;
        return f;
    };
    std::vector<gfx::ReflexFrameTimes> first = {frame(12, 0), frame(10, 13000), frame(11, 15000), frame(9, 13000)};
    gfx::LatencyBreakdown report{};
    std::vector<float> samples;
    const std::uint64_t last = gfx::accumulateReflexReport(first, 9, report, samples);
    check(last == 11 && samples.size() == 2 && approx(samples[0], 12.0f) && approx(samples[1], 14.0f) &&
              report.samples == 2 && approx(report.pc_latency_ms, 12.25f),
          "consulta de Reflex: en orden de presentID, sin los ya medidos ni el que sigue en la GPU",
          std::to_string(last) + " " + std::to_string(samples.size()));
    std::vector<gfx::ReflexFrameTimes> second = {frame(13, 0), frame(12, 13000), frame(11, 15000)};
    samples.clear();
    const std::uint64_t next = gfx::accumulateReflexReport(second, last, report, samples);
    check(next == 12 && samples.size() == 1 && approx(samples[0], 12.0f) && report.samples == 3,
          "el frame que estaba en vuelo se mide en la consulta siguiente");
    std::vector<gfx::ReflexFrameTimes> none = {frame(14, 0)};
    samples.clear();
    check(gfx::accumulateReflexReport(none, next, report, samples) == next && samples.empty() && report.samples == 3,
          "solo frames en vuelo: nada (el ultimo medido no cambia)");
}

// (Revision) hdrGain y hdrUiCover repiten en C++ lineas de los shaders, y el
// mapa de ganancia repite lo que hace la composicion entre el tono y la LUT:
// si alguien cambia o anade un paso ahi en el shader y no en el bloque
// CRAMION_HDR_GAIN ni en DisplayOutput.cpp, las pruebas de arriba dejan de
// probar lo que va en la GPU. Se comparan sin comentarios ni espacios con las
// fuentes (junto a esta, por __FILE__); sin ellas falla (una prueba que se
// salta sola no avisaria de nada).
std::string withoutSpaces(std::string text) {
    text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char c) { return std::isspace(c) != 0; }),
               text.end());
    return text;
}

std::string withoutComments(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "//") == 0) {
            i = text.find('\n', i);
            if (i == std::string::npos) break;
        }
        out += text[i];
    }
    return out;
}

std::string shaderSource(const char* name) {
    const std::filesystem::path dir =
        std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "CramionFX" / "shaders";
    std::ifstream in(dir / name, std::ios::binary);
    if (!in) return {};
    return withoutSpaces(
        withoutComments(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())));
}

// Lo que hay entre `from` y `to` (sin incluirlos), o "<no esta>".
std::string between(const std::string& text, const char* from, const char* to) {
    const std::string a = withoutSpaces(from);
    const std::size_t begin = text.find(a);
    if (begin == std::string::npos) return "<no esta>";
    const std::size_t end = text.find(withoutSpaces(to), begin + a.size());
    if (end == std::string::npos) return "<no esta>";
    return text.substr(begin + a.size(), end - begin - a.size());
}

void testShaderSync() {
    std::printf("Salida HDR: los shaders y su copia en C++ (hdrGain, hdrUiCover)\n");
    const std::string composite = shaderSource("composite.frag");
    const std::string output = shaderSource("hdr_output.frag");
    check(!composite.empty() && !output.empty(), "las fuentes de composite.frag y hdr_output.frag (por __FILE__)",
          (std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "CramionFX" / "shaders")
              .string());
    if (composite.empty() || output.empty()) return;
    const auto all = [](const std::string& text, std::initializer_list<const char*> lines, std::string& missing) {
        for (const char* line : lines) {
            if (text.find(withoutSpaces(line)) == std::string::npos) missing += std::string(" [") + line + "]";
        }
        return missing.empty();
    };
    check(composite.find(withoutSpaces("return dot(c, vec3(0.2126, 0.7152, 0.0722));")) != std::string::npos,
          "composite.frag: la luminancia (Rec. 709) que usa hdrGain");
    // Entre el tono del SDR y la LUT, exactamente la saturacion, la viveza y
    // el tope (lo que el mapa aplica a los dos lados): un paso nuevo ahi hay
    // que llevarlo tambien al bloque CRAMION_HDR_GAIN y a hdrGain.
    const std::string after_tone = between(composite, "color = applyTone(color, tonemapper);",
                                           "if (settings.lut_min.w > 0.0) {");
    const std::string expected = withoutSpaces(
        "color = max(mix(vec3(luminance(color)), color, settings.tone.z), vec3(0.0));"
        "float chroma = max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b));"
        "color = max(mix(vec3(luminance(color)), color, 1.0 + settings.look.x * (1.0 - chroma)), vec3(0.0));"
        "color = min(color, vec3(1.0));");
    check(after_tone == expected,
          "composite.frag: entre el tono y la LUT solo la saturacion, la viveza y el tope (lo que repite el mapa)",
          after_tone);
    // (Revision) Y las dos variantes parten del mismo color: el bloque
    // CRAMION_HDR_GAIN empieza con el tono del SDR y la composicion normal hace
    // ese mismo tono justo despues del bloque (un paso nuevo antes del tono que
    // quedara entre el #endif y el tono solo lo veria la imagen, no el mapa).
    check(composite.find(withoutSpaces("#ifdef CRAMION_HDR_GAIN {"
                                       "float peak = max(hdr_gain.params.x, 1.0);"
                                       "vec3 sdr = applyTone(color, tonemapper);")) != std::string::npos &&
              composite.find(withoutSpaces("#endif color = applyTone(color, tonemapper);")) != std::string::npos,
          "composite.frag: el mapa y la imagen parten del mismo color (nada entre el bloque y el tono del SDR)");
    std::string missing;
    check(all(composite,
              {"vec3 extended = applyTone(color / peak, tonemapper) * peak;",
               "float w = smoothstep(0.5, 0.95, max(sdr.r, max(sdr.g, sdr.b)));",
               "vec3 hdr = mix(sdr, max(sdr, extended), w);",
               "vec3 s = max(mix(vec3(luminance(sdr)), sdr, settings.tone.z), vec3(0.0));",
               "vec3 h = max(mix(vec3(luminance(hdr)), hdr, settings.tone.z), vec3(0.0));",
               "float chroma = max(s.r, max(s.g, s.b)) - min(s.r, min(s.g, s.b));",
               "float vibrance = 1.0 + settings.look.x * (1.0 - chroma);",
               "s = min(max(mix(vec3(luminance(s)), s, vibrance), vec3(0.0)), vec3(1.0));",
               "h = min(max(mix(vec3(luminance(h)), h, vibrance), vec3(0.0)), vec3(peak));",
               "vec3 gain = vec3(1.0);",
               "gain[i] = s[i] > 1e-4 ? clamp(h[i] / s[i], 0.0, peak) : 1.0;",
               "if (int(settings.color_filter.w + 0.5) > 0) {",
               "float lum_gain = clamp(luminance(h) / max(luminance(s), 1e-4), 1.0, peak);",
               "gain = mix(gain, vec3(lum_gain), clamp(settings.lift.w, 0.0, 1.0));"},
              missing),
          "composite.frag (CRAMION_HDR_GAIN): las formulas de hdrGain", missing);
    missing.clear();
    check(all(output,
              {"float paper = max(push.paper_white, 1.0);", "float peak = max(push.max_nits / paper, 1.0);",
               "gain = clamp(texture(gain_map, v_uv).rgb, vec3(0.0), vec3(peak));",
               "float cover = clamp(max(d.r, max(d.g, d.b)) * 255.0 - 1.0, 0.0, 1.0);"},
              missing),
          "hdr_output.frag: el pico (hdrPeakRatio), el tope de la ganancia y la mascara (hdrUiCover)", missing);
}

}  // namespace

int main() {
    testCubeParser();
    testFormatChoice();
    testLatency();
    testComponent();
    testHdrGain();
    testLutCache();
    testReflex();
    testShaderSync();
    std::printf("\n%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
