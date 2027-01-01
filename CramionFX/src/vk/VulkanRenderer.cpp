#include "CramionFX/vk/VulkanCompat.h"
#include "CramionFX/vk/PipelineBatch.h"
#include "CramionFX/vk/SurfaceShaderBuilder.h"
#include "CramionFX/vk/VulkanRenderer.h"

#include "CramionFX/asset/CloseDetail.h"
#include "CramionFX/asset/ImageFile.h"
#include "CramionFX/core/CpuZones.h"
#include "CramionFX/core/Parallel.h"
#include "CramionFX/core/Vfs.h"
#include "CramionFX/scene/Scene.h"
#include "CramionFX/vk/GpuTypes.h"

#include "../core/PartTimes.h"
#include "ActorList.h"

#include <stb_image.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace cramion::gfx {

namespace {

// Error en pantalla (pixeles de la imagen interna) del LOD de los personajes
// en la vista (con 1 px asomaba la piel por mangas y pantalones ajustados a
// 6 m); CRAMION_SKINNED_LOD=old: el de los rigidos (A/B).
constexpr float kAnimatedLodPixels = 0.5f;
// CRAMION_LIGHT_TILES=0: sin teselas de luces puntuales (para comparar).
bool lightTilesEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("CRAMION_LIGHT_TILES");
        return value == nullptr || std::strcmp(value, "0") != 0;
    }();
    return enabled;
}

bool oldAnimatedLods() {
    static const bool old = [] {
        const char* v = std::getenv("CRAMION_SKINNED_LOD");
        return v != nullptr && std::strcmp(v, "old") == 0;
    }();
    return old;
}

// --- Fundido de LOD (dither crossfade) ---
// Al cambiar de LOD un rigido o un personaje, durante kLodFadeSeconds se
// dibujan los dos niveles con tramas complementarias (lodFadeDiscard en
// lightmap_common.glsl): el TAA/FSR/DLSS lo promedia en un fundido en vez de
// un salto. CRAMION_LOD_FADE=0: sin fundido (salto seco, como antes).
constexpr float kLodFadeSeconds = 0.35f;
// Histeresis de los LODs (vista principal): un nivel mas simple solo entra
// cuando su error en pantalla baja de este factor del permitido; uno con mas
// detalle, en cuanto el actual se pasa. Asi un objeto a la distancia de un
// cambio (la camara que se para ahi, el zoom que va y viene un poco) no salta
// de nivel en nivel: con 0.85 el margen es ~18 % de la distancia.
constexpr float kLodHysteresis = 0.85f;
bool lodFadeEnabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("CRAMION_LOD_FADE");
        return v == nullptr || std::strcmp(v, "0") != 0;
    }();
    return enabled;
}

// --- Cambiar recursos de los frames sin parar toda la GPU (ROADMAP P1, punto 5) ---
// Las sombras locales que se crean o se sueltan, los destinos de otra
// resolucion (el presupuesto adaptativo la mueve en pleno juego) y los
// samplers de otro filtrado se cambian al empezar el frame. Antes con
// vkDeviceWaitIdle: toda la GPU, tambien las subidas del streaming en la cola
// de transferencia, con los mutex de las dos colas tomados (los hilos del
// streaming no podian enviar) y sin tope si la GPU se colgaba. Lo que se
// cambia solo lo usan los command buffers de los frames (los envios sin
// espera de la cola de graficos son copias y barreras, sin sets ni samplers):
// basta esperar a las fences de los frames en vuelo (waitFramesInFlight, con
// tope), como rebindRenderTexture. CRAMION_REPLACE_WAIT_IDLE=1: como antes.
bool replaceWaitsWholeGpu() {
    static const bool whole = [] {
        const char* v = std::getenv("CRAMION_REPLACE_WAIT_IDLE");
        return v != nullptr && std::strcmp(v, "1") == 0;
    }();
    return whole;
}

// %LOCALAPPDATA%/Cramion/ShaderCache/<aplicacion>.bin (una por programa: el
// editor y cada juego exportado).
std::filesystem::path pipelineCacheFile(const char* app_name) {
    std::filesystem::path base;
    if (const char* local = std::getenv("LOCALAPPDATA"); local != nullptr && *local != '\0') {
        base = std::filesystem::path(local);
    } else {
        std::error_code error;
        base = std::filesystem::temp_directory_path(error);
    }
    std::string name = app_name != nullptr && *app_name != '\0' ? app_name : "Cramion";
    for (char& c : name) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') c = '_';
    }
    return base / "Cramion" / "ShaderCache" / std::filesystem::path(std::u8string(name.begin(), name.end())).concat(".bin");
}

}  // namespace
namespace {

using core::Vec3;
using core::Vec4;

// Barrera de layout para una imagen de color completa.
vk::ImageMemoryBarrier2 colorBarrier(vk::Image image, vk::ImageLayout old_layout,
                                     vk::ImageLayout new_layout,
                                     vk::PipelineStageFlags2 src_stage,
                                     vk::AccessFlags2 src_access,
                                     vk::PipelineStageFlags2 dst_stage,
                                     vk::AccessFlags2 dst_access) {
    vk::ImageMemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.image = image;
    barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    return barrier;
}

// Balance de blancos como el de Unity (ColorUtils.ComputeColorBalance): la
// temperatura y el tinte (-100..100) desplazan el blanco de referencia D65 por
// el locus del iluminante estandar, y el resultado son los factores por los
// que se multiplica el color en espacio LMS (composite.frag). 0, 0 = (1,1,1).
Vec3 whiteBalanceLms(float temperature, float tint) {
    const float t1 = temperature / 65.0f;
    const float t2 = tint / 65.0f;
    const float x = 0.31271f - t1 * (t1 < 0.0f ? 0.1f : 0.05f);
    const float standard_illuminant_y = 2.87f * x - 3.0f * x * x - 0.27509507f;
    const float y = standard_illuminant_y + t2 * 0.05f;

    // CIE xy (Y = 1) -> XYZ -> LMS.
    const float big_x = x / y;
    const float big_z = (1.0f - x - y) / y;
    const float l = 0.7328f * big_x + 0.4296f - 0.1624f * big_z;
    const float m = -0.7036f * big_x + 1.6975f + 0.0061f * big_z;
    const float s = 0.0030f * big_x + 0.0136f + 0.9834f * big_z;

    // El blanco D65 en LMS, dividido por el nuevo.
    return Vec3{0.949237f / l, 1.03542f / m, 1.08728f / s};
}

// Desenfoque maximo de la profundidad de campo (diametro, fraccion del alto).
constexpr float kDofWidest = 0.025f;

// Barrera de una imagen de color que acaba de escribirse como destino y pasa a
// leerse como textura en el siguiente fragment shader.
vk::ImageMemoryBarrier2 writtenToSampled(vk::Image image) {
    return colorBarrier(image, vk::ImageLayout::eColorAttachmentOptimal,
                        vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::AccessFlagBits2::eShaderSampledRead);
}

// Barrera de una imagen que se va a sobrescribir entera como destino. Lo que
// tuviera antes no importa (layout indefinido), pero hay que esperar a que la
// lectura anterior como textura haya terminado.
vk::ImageMemoryBarrier2 discardToAttachment(vk::Image image) {
    return colorBarrier(image, vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eColorAttachmentOptimal,
                        vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::AccessFlagBits2::eShaderSampledRead,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentWrite);
}

void pipelineBarrier(const vk::raii::CommandBuffer& cmd,
                     vk::ArrayProxy<const vk::ImageMemoryBarrier2> barriers) {
    vk::DependencyInfo dependency{};
    dependency.imageMemoryBarrierCount = barriers.size();
    dependency.pImageMemoryBarriers = barriers.data();
    compat::pipelineBarrier(cmd, dependency);
}

// Dibuja un triangulo a pantalla completa sobre `target` con el pipeline y el
// set indicados. `load` conserva el contenido (mezcla aditiva del bloom).
template <typename Push>
void drawFullscreen(const vk::raii::CommandBuffer& cmd, const FullscreenPass& pass,
                    const vk::raii::DescriptorSet* set, const VulkanImage& target,
                    const Push* push, bool load = false) {
    const vk::Extent2D extent = target.extent();

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *target.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = load ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eDontCare;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);

    compat::beginRendering(cmd, rendering_info);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pass.pipeline());
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                    static_cast<float>(extent.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    if (set != nullptr) {
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pass.layout(), 0, **set,
                               nullptr);
    }
    if (push != nullptr) {
        cmd.pushConstants<Push>(*pass.layout(), vk::ShaderStageFlagBits::eFragment, 0, *push);
    }
    cmd.draw(3, 1, 0, 0);
    compat::endRendering(cmd);
}

// Barrera de memoria global entre etapas (buffers de la auto-exposicion).
void memoryBarrier(const vk::raii::CommandBuffer& cmd, vk::PipelineStageFlags2 src_stage,
                   vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage,
                   vk::AccessFlags2 dst_access) {
    vk::MemoryBarrier2 barrier{};
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;

    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(barrier);
    compat::pipelineBarrier(cmd, dependency);
}

// Iluminancia con la que el sol y la luna iluminan la atmosfera. La del sol
// parte de pi veces la intensidad de la luz direccional de mediodia (Scene),
// la escala fisica, y se dobla para compensar la dispersion multiple que la
// LUT solo aproxima: con ella, la luz del cielo en sombra queda en ~1/6 de la
// del sol, como en un dia despejado real.
// La luna refleja una fraccion minima de la luz del sol.
constexpr float kSunIlluminance = 3.14159265f * 2.4f * 2.0f;
constexpr float kMoonIlluminance = 0.02f;

float smoothstepf(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// float -> half (con redondeo; sin NaN ni infinitos: se recorta al mayor finito).
std::uint16_t skyHalf(float value) {
    const auto bits = std::bit_cast<std::uint32_t>(value);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const std::int32_t exponent = static_cast<std::int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    std::uint32_t mantissa = bits & 0x7FFFFFu;
    if (exponent <= 0) {
        if (exponent < -10) return static_cast<std::uint16_t>(sign);
        mantissa |= 0x800000u;
        const auto shift = static_cast<std::uint32_t>(14 - exponent);
        return static_cast<std::uint16_t>(sign | ((mantissa + (1u << (shift - 1))) >> shift));
    }
    if (exponent >= 31) return static_cast<std::uint16_t>(sign | 0x7BFFu);
    const std::uint32_t rounded = mantissa + 0x1000u;
    if (rounded & 0x800000u) {
        return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent + 1) << 10));
    }
    return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent) << 10) | (rounded >> 13));
}

// packHalf2x16 de GLSL: `a` en los 16 bits bajos.
std::uint32_t skyPackHalf2(float a, float b) {
    return static_cast<std::uint32_t>(skyHalf(a)) | (static_cast<std::uint32_t>(skyHalf(b)) << 16);
}

// Escala de los colores del degradado del cielo: con intensidad 1 un azul de
// cielo claro queda con el brillo del cielo fisico de mediodia (su cenit
// ronda 0.1-0.45 y el horizonte 1-1.4 en lineal; ver sky_lut.frag).
constexpr float kSkyGradientScale = 1.5f;

// Color del cielo del componente Sky en la constante de la LUT (custom,
// sun_tint y colors). Con el modo fisico y el tinte blanco queda todo a cero
// (y el tinte a 1): la LUT es la de siempre.
void fillSkyColors(GpuSkyPush& push, const SkyColorSettings& sky, core::Vec3 to_sun) {
    using core::Vec3;
    const auto linear = [](Vec3 c) {
        return Vec3{std::pow(std::max(c.x, 0.0f), 2.2f), std::pow(std::max(c.y, 0.0f), 2.2f),
                    std::pow(std::max(c.z, 0.0f), 2.2f)};
    };
    const Vec3 tint = linear(sky.sun_tint);
    push.sun_tint = core::Vec4{tint.x, tint.y, tint.z, 0.0f};
    push.custom = core::Vec4{};
    std::fill(std::begin(push.colors), std::end(push.colors), 0u);
    if (sky.mode <= 0 || sky.mode > 2 || sky.blend <= 0.0f) return;

    const float scale = std::max(sky.intensity, 0.0f) * kSkyGradientScale;
    const auto put = [&](std::size_t i, Vec3 color, float elevation) {
        const Vec3 c = linear(color) * scale;
        push.colors[(i / 2) * 4 + (i % 2) * 2 + 0] = skyPackHalf2(c.x, c.y);
        push.colors[(i / 2) * 4 + (i % 2) * 2 + 1] = skyPackHalf2(c.z, elevation);
    };
    float stops = 0.0f;
    if (sky.mode == 2 && !sky.stops.empty()) {
        std::vector<SkyColorSettings::Stop> sorted(sky.stops.begin(),
                                                   sky.stops.begin() + static_cast<std::ptrdiff_t>(std::min(
                                                       sky.stops.size(), SkyColorSettings::kMaxStops)));
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const SkyColorSettings::Stop& a, const SkyColorSettings::Stop& b) {
                             return a.elevation < b.elevation;
                         });
        for (std::size_t i = 0; i < sorted.size(); ++i) {
            put(i, sorted[i].color, std::clamp(sorted[i].elevation, -90.0f, 90.0f));
        }
        stops = static_cast<float>(sorted.size());
    } else {
        // Tres colores (o paradas sin ninguna: los tres colores). Con colores
        // por hora: dia arriba, atardecer con el sol bajo, noche bajo el
        // horizonte (mezcla suave por la altura del sol).
        Vec3 zenith = sky.zenith, horizon = sky.horizon, ground = sky.ground;
        if (sky.time_colors) {
            const float y = to_sun.y;
            const float day = smoothstepf(0.05f, 0.25f, y);
            const float night = 1.0f - smoothstepf(-0.15f, -0.02f, y);
            const float sunset = std::max(1.0f - day - night, 0.0f);
            zenith = sky.zenith * day + sky.sunset_zenith * sunset + sky.night_zenith * night;
            horizon = sky.horizon * day + sky.sunset_horizon * sunset + sky.night_horizon * night;
            ground = sky.ground * day + sky.sunset_ground * sunset + sky.night_ground * night;
        }
        put(0, zenith, 90.0f);
        put(1, horizon, 0.0f);
        put(2, ground, -90.0f);
    }
    push.custom = core::Vec4{std::clamp(sky.blend, 0.0f, 1.0f), std::clamp(sky.curve, 0.05f, 32.0f), stops,
                             std::max(sky.sun_halo, 0.0f) * scale / kSkyGradientScale};
}

vk::Extent2D bloomLevelExtent(vk::Extent2D screen, std::uint32_t level) {
    return vk::Extent2D{std::max(screen.width >> (level + 1), 1u),
                        std::max(screen.height >> (level + 1), 1u)};
}

core::Vec2 inverseExtent(vk::Extent2D extent) {
    return core::Vec2{1.0f / static_cast<float>(extent.width),
                      1.0f / static_cast<float>(extent.height)};
}

Vec4 toVec4(const Vec3& v, float w) {
    return Vec4{v.x, v.y, v.z, w};
}

// Sonda de reflexion. Cada cara cuesta casi un frame entero (sombras,
// geometria e iluminacion desde la sonda), asi que se recaptura poco:
//   - en cuanto cambia la luz de otra forma (color o intensidad del sol, del
//     ambiente, luces locales, sombras / GI / nubes encendidas o apagadas):
//     un cambio relativo de mas de kProbeLightChange. La GI lee de la sonda
//     lo que no esta en pantalla; sin esto no se enteraba hasta moverse,
//   - cuando la luz direccional gira mas de ~5 grados (sus sombras y su color
//     ya no cuadran; con el ciclo de dia, cada ~0.7 s),
//   - cuando la camara se ha alejado mas de kProbeMoveDistance y va despacio
//     (al pararse), o mas de kProbeFarDistance aunque siga corriendo: la
//     correccion de paralaje aguanta bastantes metros,
//   - cuando la camara se va a donde la sonda no ve (otra habitacion) o se
//     queda quieta entre dos capturas; si vuelve al lado del cubo anterior,
//     se vuelve a el sin capturar (probeCaptureDue).
// Y solo una cara cada kProbeFaceInterval frames, para repartir el coste.
// Las CVars render.probe.* cambian el reparto, el tiempo minimo entre
// capturas y la distancia de dibujo (por defecto, segun el nivel de la GPU).
constexpr float kProbeMoveDistance = 4.0f;
constexpr float kProbeFarDistance = 15.0f;
constexpr float kProbeSlowSpeed = 1.5f;  // m/s
constexpr float kProbeLightCos = 0.99619f;
constexpr std::uint64_t kProbeFaceInterval = 2;
constexpr float kProbeLightChange = 0.03f;

// true si alguna entrada cambio mas de `tolerance` (relativo; absoluto cerca
// de cero) o cambio el numero de entradas (se anadio o quito una luz).
bool signatureChanged(const std::vector<float>& a, const std::vector<float>& b,
                      float tolerance) {
    if (a.size() != b.size()) {
        return true;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::abs(a[i] - b[i]) > tolerance * std::max(1.0f, std::abs(b[i]))) {
            return true;
        }
    }
    return false;
}
// Fundido de la sonda anterior a la nueva. (Con 0.35 s, al recapturar en una
// habitacion la luz cambiaba casi de golpe.)
constexpr float kProbeFadeSeconds = 0.5f;
// La camara se ha ido a donde la sonda no ve (otra habitacion): recaptura sin
// esperar a que se pare, si esta a mas de kProbeLostMinDistance del centro y
// mas alla de lo que la sonda ve en esa direccion (con margen).
constexpr float kProbeLostMinDistance = 1.0f;
constexpr float kProbeLostMargin = 0.35f;
// Lo que tarda un cubo en perder (o recuperar) la confianza cuando la camara
// se va a donde no ve (o vuelve).
constexpr float kProbeTrustSeconds = 0.25f;
// Despacio durante esto es pararse (no darse la vuelta): entonces se recaptura.
constexpr float kProbeStopSeconds = 0.3f;
// Parado a mas de esto del cubo actual y casi igual de cerca del otro, que
// tambien ve la camara (entre las dos capturas): se recaptura alli...
constexpr float kProbeBetweenDistance = 1.5f;
// ...si esta quieto de verdad (por debajo de kProbeSlowSpeed tambien se anda:
// andando despacio hacia la puerta se recapturaba fuera, encima del cubo de
// la habitacion).
constexpr float kProbeStillSpeed = 0.5f;  // m/s
// Pasadas del filtro espacial de la luz rebotada (separacion 1, 2, 4, 8, 16).
constexpr std::uint32_t kGiAtrousIterations = 5;
// Filtro temporal de las sombras por rayos: peso minimo del rayo nuevo (la
// penumbra promedia ~10 frames; lo que cambia de verdad lo recorta la
// vecindad y no espera).
constexpr float kRtShadowMinAlpha = 0.1f;
// Pasadas del filtro espacial de los reflejos por rayos (separacion 1, 2, 4
// y 8). Con 2 (hasta 9x9) el radio de lo satinado no llegaba; las pasadas
// grandes solo leen vecinos donde el radio del lobulo lo pide (si no, salen
// al principio).
constexpr std::uint32_t kReflectionAtrousIterations = 4;
struct ReflectionAtrousPush {
    std::int32_t step = 1;
    std::int32_t last = 0;  // 1 = ultima pasada (alfa = confianza)
    std::int32_t pad[2] = {0, 0};
};

// Constantes de push del filtro de la GI (gi_temporal.comp, gi_atrous.comp).
struct GiTemporalPush {
    core::Mat4 previous_view_projection = core::Mat4::identity();
    Vec4 params{};  // x = hay historia valida
};
struct GiAtrousPush {
    std::int32_t step = 1;
    std::int32_t pad[3] = {0, 0, 0};
};

// Mapa de lluvia: resolucion (con ~180 m de escenario, texeles de ~9 cm).
constexpr std::uint32_t kRainMapSize = 2048;
constexpr float kShelterRadius = 4.0f;  // m: desde aqui algo animado (un jefe, un dragon) tapa la lluvia

// Barrera de layout para un rango de capas de un array de profundidad.
vk::ImageMemoryBarrier2 depthLayersBarrier(vk::Image image, std::uint32_t base_layer,
                                           std::uint32_t layer_count, vk::ImageLayout old_layout,
                                           vk::ImageLayout new_layout) {
    vk::ImageMemoryBarrier2 barrier{};
    if (new_layout == compat::depthAttachmentLayout()) {
        // Antes la leia la pasada de iluminacion (de este o del frame anterior).
        barrier.srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
        barrier.srcAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
        barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                               vk::PipelineStageFlagBits2::eLateFragmentTests;
        barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    } else {
        barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests;
        barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
        barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
        barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    }
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.image = image;
    barrier.subresourceRange =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, base_layer, layer_count};
    return barrier;
}

}  // namespace

VulkanRenderer::~VulkanRenderer() {
    shutdown();
}

// -----------------------------------------------------------------------------
// Inicializacion y apagado
// -----------------------------------------------------------------------------

void VulkanRenderer::initialize(const EngineInfo& info, NativeWindow window, std::uint32_t width,
                                std::uint32_t height) {
    if (initialized_) {
        return;
    }

    window_width_ = width;
    window_height_ = height;
    core::PartTimes times("Crear el renderizador");

    // Shaders compilados para esta GPU (cache en disco: decenas de MB, a veces mas
    // de cien): se leen mientras se crea el dispositivo.
    const std::filesystem::path cache_file = pipelineCacheFile(info.app_name);
    device_.readPipelineCacheAhead(cache_file);

    const auto report = [&](float fraction, const char* what) {
        if (loading_callback_) loading_callback_(fraction, what);
        if (splash_) presentSplash(fraction);  // setSplashImage (Android, Linux)
    };
    report(0.0f, "Iniciando Vulkan");
    // VR: el runtime de OpenXR dice que extensiones y que GPU (la del casco).
    xr_app_name_ = info.app_name != nullptr && *info.app_name != '\0' ? info.app_name : "Cramion";
    xr_runtime_choice_ = info.xr_runtime;
    std::vector<std::string> xr_instance_extensions;
    if (info.enable_xr) {
        report(0.0f, "Buscando el casco de VR");
        if (xr_.createInstance(xr_app_name_.c_str(), static_cast<xr::RuntimeChoice>(info.xr_runtime))) {
            xr_instance_extensions = xr_.requiredInstanceExtensions();
        }
    }
    // Las que piden SteamVR y Meta para compartir las imagenes del casco, si
    // existen (no cuestan nada): asi el casco se puede conectar despues, al
    // dar Play en VR, sin crear Vulkan otra vez.
    std::vector<std::string> xr_optional_instance_extensions;
    std::vector<std::string> xr_optional_device_extensions;
#if defined(_WIN32)
    if (xr::XrSystem::compiled()) {
        xr_optional_instance_extensions = {"VK_KHR_external_memory_capabilities", "VK_KHR_get_physical_device_properties2",
                                           "VK_KHR_external_fence_capabilities", "VK_KHR_external_semaphore_capabilities",
                                           "VK_NV_external_memory_capabilities"};
        xr_optional_device_extensions = {"VK_KHR_external_memory",           "VK_KHR_external_memory_win32",
                                         "VK_KHR_external_semaphore",        "VK_KHR_external_semaphore_win32",
                                         "VK_KHR_external_fence",            "VK_KHR_external_fence_win32",
                                         "VK_KHR_timeline_semaphore",        "VK_KHR_dedicated_allocation",
                                         "VK_KHR_get_memory_requirements2",  "VK_KHR_win32_keyed_mutex"};
    }
#endif
    // DLSS (NGX) pide sus extensiones (se anaden si existen).
    std::vector<std::string> instance_extensions = xr_instance_extensions;
    for (const std::string& name : DlssUpscaler::instanceExtensions()) {
        if (std::find(instance_extensions.begin(), instance_extensions.end(), name) == instance_extensions.end()) {
            instance_extensions.push_back(name);
        }
    }
    times.mark("extensiones de la instancia");
    instance_.initialize(info, instance_extensions, xr_optional_instance_extensions);
    surface_.initialize(instance_, window);
    times.mark("instancia");
    VkPhysicalDevice xr_gpu = VK_NULL_HANDLE;
    std::vector<std::string> xr_device_extensions;
    if (!xr_instance_extensions.empty()) {
        xr_gpu = xr_.physicalDevice(static_cast<VkInstance>(*instance_.handle()));
        if (xr_gpu != VK_NULL_HANDLE) xr_device_extensions = xr_.requiredDeviceExtensions();
    }
    std::vector<std::string> device_extensions = xr_device_extensions;
    for (const std::string& name : DlssUpscaler::deviceExtensions(static_cast<VkInstance>(*instance_.handle()))) {
        if (std::find(device_extensions.begin(), device_extensions.end(), name) == device_extensions.end()) {
            device_extensions.push_back(name);
        }
    }
    times.mark("extensiones del dispositivo");
    device_.initialize(instance_, surface_, xr_gpu, device_extensions, xr_optional_device_extensions);
    times.mark("dispositivo");
    xr::XrSystem::setQueueMutex(&device_.queueMutex());
    {
        // DLSS: solo en GPUs NVIDIA RTX con un controlador que lo tenga. En otro
        // hilo: tarda mas que casi todo lo de aqui abajo.
        const char* local = std::getenv("LOCALAPPDATA");
        const std::filesystem::path logs = local != nullptr ? std::filesystem::path(local) / "Cramion" / "Logs" / "NGX"
                                                            : std::filesystem::temp_directory_path() / "Cramion" / "NGX";
        // (No en el modo compatible: su dispositivo no lleva las extensiones de NGX.)
        if (DlssUpscaler::compiled() && !device_.compatMode()) {
            dlss_.start(static_cast<VkInstance>(*instance_.handle()),
                        static_cast<VkPhysicalDevice>(*device_.physicalDevice()),
                        static_cast<VkDevice>(*device_.handle()), logs);
        }
    }
    foliage_pass_.prepareMeshes(device_);  // (igual: los arboles de serie, para su create)
    if (xr_gpu != VK_NULL_HANDLE && !info.xr_session) {
        // Vulkan ya esta en la GPU del casco y con sus extensiones: la sesion
        // se abrira con connectXrSession (Play on VR). Se suelta el runtime.
        std::cout << "[VR] Vulkan preparado para " << xr_.systemName() << " (" << xr_.runtimeName()
                  << "); la sesion se abre al jugar en VR\n";
        xr_.shutdown();
    } else if (xr_gpu != VK_NULL_HANDLE) {
        if (static_cast<VkPhysicalDevice>(*device_.physicalDevice()) != xr_gpu ||
            !xr_.createSession(static_cast<VkInstance>(*instance_.handle()), xr_gpu,
                               static_cast<VkDevice>(*device_.handle()), device_.queueFamilies().graphics, 0)) {
            std::cerr << "[VR] No se pudo empezar la sesion de VR: " << xr_.error() << "\n";
            xr_.shutdown();
        } else {
            createXrStaging();
        }
    } else if (!xr_instance_extensions.empty()) {
        xr_.shutdown();
    }

    // Cuantos pipelines hubo la ultima vez (para el porcentaje).
    std::filesystem::path count_file = cache_file;
    count_file += ".count";
    std::uint32_t expected = 0;
    {
        std::ifstream in(count_file);
        in >> expected;
    }
    if (expected == 0) expected = 64;
    device_.loadPipelineCache(cache_file);
    const std::uint32_t first = device_.pipelinesCreated();
    device_.setPipelineCallback([&](std::uint32_t created) {
        const float done = std::min(static_cast<float>(created - first) / static_cast<float>(expected), 1.0f);
        report(0.05f + 0.93f * done, "Compilando shaders");
    });
    report(0.05f, "Compilando shaders");
    // Perfil de hardware: VRAM (el heap local mas grande) y tipo de GPU.
    {
        const vk::PhysicalDeviceProperties properties = device_.physicalDevice().getProperties();
        const vk::PhysicalDeviceMemoryProperties memory = device_.physicalDevice().getMemoryProperties();
        std::uint64_t vram = 0;
        for (std::uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
            if (memory.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal) {
                vram = std::max<std::uint64_t>(vram, memory.memoryHeaps[i].size);
            }
        }
        hardware_.gpu_name = device_.name();
        hardware_.vram_mb = vram >> 20;
        hardware_.integrated = properties.deviceType == vk::PhysicalDeviceType::eIntegratedGpu;
        hardware_.ray_tracing = device_.rayTracingSupported();
        hardware_.tier = tierFor(hardware_.vram_mb, hardware_.integrated);
        // Perfil forzado (pruebas de gama baja en un PC potente, o una GPU mal
        // detectada): CRAMION_HARDWARE_TIER=low|medium|high|ultra.
        if (const char* forced = std::getenv("CRAMION_HARDWARE_TIER")) {
            const std::string tier = forced;
            if (tier == "low") hardware_.tier = HardwareTier::Low;
            else if (tier == "medium") hardware_.tier = HardwareTier::Medium;
            else if (tier == "high") hardware_.tier = HardwareTier::High;
            else if (tier == "ultra") hardware_.tier = HardwareTier::Ultra;
        }
        budget_.setStartLevels(hardware_.tier);
        updateRenderScaleStart();  // por si los ajustes llegaron antes
        // Hierba y arboles: densidad, distancias y detalle segun la gama.
        terrain_pass_.setQualityTier(hardware_.tier);
        foliage_pass_.setQualityTier(hardware_.tier);
        asset::setMaxTextureSize(desiredTextureSize());
        // Sin texturas BC (Mali, PowerVR...): los DDS se descomprimen al cargar.
        asset::setDecodeBlockCompressed(!device_.textureCompressionBcSupported());
        std::cout << "[Rendimiento] Perfil de hardware: " << tierName(hardware_.tier) << " (" << hardware_.gpu_name
                  << ", " << hardware_.vram_mb << " MB de VRAM" << (hardware_.integrated ? ", integrada" : "")
                  << ")\n";
    }
    times.mark("DLSS, cache y perfil");
    if (setup_callback_) {
        setup_callback_();
        setup_callback_ = nullptr;
    }
    prepareSwapchainOutput();  // HDR y Reflex pedidos antes de crearla
    times.mark("ajustes");
    // Pantalla de arranque: las imagenes, tambien destino de copias (solo
    // hasta finishSplash, que la rehace sin ese uso).
    if (splash_) swapchain_.setExtraUsage(vk::ImageUsageFlagBits::eTransferDst);
    swapchain_.initialize(device_, surface_, width, height);
    times.mark("swapchain");
    settings_dirty_ = false;    // (los ajustes que llegaron antes ya van en ella...
    shadow_map_dirty_ = false;  // ...y en el mapa de sombras de aqui abajo)
    if (splash_) presentSplash(0.05f);  // ya en pantalla mientras se compilan los shaders
    // Arranco minimizado: el primer frame con area rehace swapchain y destinos.
    if (!swapchain_.isValid()) framebuffer_resized_ = true;
    // El tope de VRAM (applyEffectiveGraphics) antes del primer G-buffer: a
    // tamano completo en una ventana enorme ya no cabia lo que viene detras.
    applyEffectiveGraphics();
    targets_dirty_ = false;
    computeRenderExtent();
    gbuffer_.create(device_, render_extent_);
    PipelineBatch pipelines(device_);  // los de todas las pasadas, en varios hilos
    // Modo compatible (moviles): el escenario se recorta en la CPU
    // (drawCpuActors); cull.comp pide 5 storage buffers y los comandos
    // indirectos con firstInstance fallan en varios drivers de movil.
    if (!device_.compatMode()) gpu_culling_.create(device_);
    gpu_profiler_.create(device_, kMaxFramesInFlight);
    createRenderTargets();
    createOutputTargets();
    shadow_map_.create(device_, desiredShadowResolution(), wantsFarShadowLayer());
    shadow_cache_valid_ = {};
    shadow_cache_layout_ready_ = false;
    cascades_clear_ = false;
    far_level_valid_ = {};
    far_layer_ready_ = false;
    local_shadow_maps_.create(device_);
    times.mark("destinos");

    // La iluminacion escribe en HDR; la composicion lo lleva a 8 bits y el
    // FXAA es quien escribe en la swapchain.
    lighting_pass_.create(device_, kHdrFormat);
    // (Formato SDR de la UI: en HDR el FXAA va a una imagen aparte.)
    post_process_pass_.create(device_, swapchain_.uiFormat());
    skinned_pass_.create(device_, gbuffer_, shadow_map_.format(), kHdrFormat);
    {
        // Geometria virtualizada (solo con mesh shaders): sus pipelines se crean en su
        // hilo cuando una escena traiga la primera malla grande.
        const auto formats = gbuffer_.colorFormats();
        virtual_geometry_.create(device_, *skinned_pass_.frameSetLayout(), *skinned_pass_.materialSetLayout(),
                                 VirtualGeometry::Formats{{formats.begin(), formats.end()}, gbuffer_.depthFormat(),
                                                          shadow_map_.format()});
    }
    // Terrenos: comparten el set 0 de la geometria (camara, lluvia, decals).
    water_pass_.create(device_, skinned_pass_.frameSetLayout(), skinned_pass_.glassSetLayout(), kHdrFormat,
                       gbuffer_.depthFormat(), kMaxFramesInFlight);
    water_sight_.create(device_, kMaxFramesInFlight);
    terrain_pass_.create(device_, skinned_pass_.frameSetLayout(), gbuffer_.colorFormats(), gbuffer_.depthFormat(),
                         shadow_map_.format(), kMaxFramesInFlight);
    voxel_pass_.create(device_, skinned_pass_.frameSetLayout(), gbuffer_.colorFormats(), gbuffer_.depthFormat(),
                       shadow_map_.format(), kMaxFramesInFlight);
    water_pass_.setVoxelSource(&voxel_pass_);  // el agua de bloques se dibuja en el pase del agua
    PipelineBatch::into(water_solid_pipeline_,
                        [&] { return skinned_pass_.createWaterSolidPipeline(device_, WaterField::kSolidFormat); });
    foliage_pass_.create(device_, skinned_pass_.frameSetLayout(), gbuffer_.colorFormats(), gbuffer_.depthFormat(),
                         shadow_map_.format(), kMaxFramesInFlight);
    times.mark("mallas, agua, terreno y plantas");
    // Liquidos: sombrean con el set del vidrio (escena detras, cielo, luces).
    // Modo compatible (moviles): lo que no cabe en los limites de la GPU no
    // se crea (y no se activa nunca). Los liquidos simulan con 21 storage
    // buffers en un mismo shader y grupos de 256 hilos.
    const vk::PhysicalDeviceLimits& limits = device_.limits();
    const bool compat = device_.compatMode();
    if (!compat || (limits.maxPerStageDescriptorStorageBuffers >= 21 && limits.maxComputeWorkGroupInvocations >= 256)) {
        fluid_pass_.create(device_, skinned_pass_.glassSetLayout(), kHdrFormat, gbuffer_.velocity().format(), kMaxFramesInFlight);
    } else {
        std::cout << "[Vulkan] Modo compatible: sin liquidos (la GPU no tiene los recursos por shader que piden)\n";
    }
    if (compat) {
        probe_enabled_ = false;          // VulkanRenderer::setReflectionProbeEnabled
        sky_occlusion_enabled_ = false;  // su iluminacion no la lee
    }

    {
        using Type = vk::DescriptorType;
        const std::array<Type, 3> ssao_bindings = {Type::eUniformBuffer,
                                                   Type::eCombinedImageSampler,
                                                   Type::eCombinedImageSampler};
        const std::array<Type, 1> one_texture = {Type::eCombinedImageSampler};
        const std::array<Type, 2> two_textures = {Type::eCombinedImageSampler,
                                                  Type::eCombinedImageSampler};

        FullscreenPassDesc ssao{};
        ssao.fragment_shader = "ssao.frag.spv";
        ssao.bindings = ssao_bindings;
        ssao.color_format = ssaoFormat();
        // Profundidades exactas: interpolar el depth en los bordes de los
        // objetos inventaria superficies intermedias.
        ssao.filter = vk::Filter::eNearest;
        ssao_pass_.create(device_, ssao);
        // GTAO (gtao.frag, CVar render.ao.Gtao): los mismos descriptores (usa
        // ssao_sets_) y la misma imagen, con el radio y el patron temporal por
        // push constant. Sin el shader (instalacion antigua), solo SSAO. En
        // gama baja no (ssaoFormat: alli solo SSAO); en el modo compatible, la
        // version ligera de gtao.frag (1 corte, sin normal doblada, RG16F).
        if (ssaoFormat() == kGtaoFormat || device_.compatMode()) {
            FullscreenPassDesc gtao = ssao;
            gtao.fragment_shader = "gtao.frag.spv";
            gtao.push_constant_size = sizeof(GpuGtaoPush);
            try {
                const PipelineBatch::Optional optional;
                gtao_pass_.create(device_, gtao);
            } catch (const std::exception& e) {
                std::cerr << "[Vulkan] Sin GTAO (gtao.frag): " << e.what() << "\n";
                gtao_pass_.destroy();
            }
        }

        FullscreenPassDesc bloom_down{};
        bloom_down.fragment_shader = "bloom_down.frag.spv";
        bloom_down.bindings = one_texture;
        bloom_down.push_constant_size = sizeof(GpuBloomPush);
        bloom_down.color_format = kHdrFormat;
        bloom_down_pass_.create(device_, bloom_down);

        FullscreenPassDesc bloom_up = bloom_down;
        bloom_up.fragment_shader = "bloom_up.frag.spv";
        bloom_up.additive_blend = true;
        bloom_up_pass_.create(device_, bloom_up);

        // Escena, bloom, rayos de luz, exposicion, ajustes (GpuCompositeSettings)
        // y el buffer de distorsion de las particulas. Y la profundidad: los
        // destellos del sol solo salen si en el sol se ve el cielo (sin ella,
        // un muro de voxeles muy iluminado delante del sol dejaba pasar el
        // destello).
        // (+ binding 7: la LUT 3D .cube de la gradacion, VulkanRendererOutput.cpp.)
        const std::array<Type, 8> composite_bindings = {
            Type::eCombinedImageSampler, Type::eCombinedImageSampler,
            Type::eCombinedImageSampler, Type::eStorageBuffer, Type::eUniformBuffer,
            Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eCombinedImageSampler};
        FullscreenPassDesc composite{};
        composite.fragment_shader = "composite.frag.spv";
        composite.bindings = composite_bindings;
        composite.color_format = kLdrFormat;
        composite_pass_.create(device_, composite);

        // Contorno de seleccion: lee la mascara y se mezcla (alfa) sobre la
        // imagen compuesta.
        FullscreenPassDesc outline{};
        outline.fragment_shader = "outline.frag.spv";
        outline.bindings = one_texture;
        outline.color_format = kLdrFormat;
        outline.alpha_blend = true;
        outline.filter = vk::Filter::eNearest;
        outline_pass_.create(device_, outline);
        // Contornos de juego (RM-capas): la misma mascara (R8G8, se reutiliza:
        // cada pasada la borra) con el estilo de cada pixel y los estilos en
        // las push constants (scene::GameOutlines::pack, 128 bytes).
        FullscreenPassDesc game_outline{};
        game_outline.fragment_shader = "game_outline.frag.spv";
        game_outline.bindings = one_texture;
        game_outline.push_constant_size = sizeof(std::array<std::uint32_t, 32>);
        game_outline.color_format = kLdrFormat;
        game_outline.alpha_blend = true;
        game_outline.filter = vk::Filter::eNearest;
        game_outline_pass_.create(device_, game_outline);
        // Gizmos del editor en 3D, con prueba contra el depth de la escena.
        overlay_pass_.create(device_, kLdrFormat, gbuffer_.depthFormat(), kMaxFramesInFlight);
        debug_overlay_pass_.create(device_, kLdrFormat, gbuffer_.depthFormat(), kMaxFramesInFlight);
        // UI en el mundo: sus texturas y sus paneles (igual: tras el tono).
        world_ui_pass_.create(device_, kLdrFormat, gbuffer_.depthFormat(), kMaxFramesInFlight);
        // Video: conversion YUV -> RGBA de las texturas de video y planos de camara.
        video_textures_.create(device_, kLdrFormat, kMaxFramesInFlight);
        // Particulas: sobre la imagen HDR, antes del bloom.
        particle_pass_.create(device_, kHdrFormat, gbuffer_.depthFormat(), kMaxFramesInFlight);
        // VFX Graph: particulas simuladas en la GPU (igual: sobre la HDR).
        // VFX Graph: 10 storage buffers (con las mallas y los eventos) y 17
        // texturas en un mismo shader.
        if (!compat || (limits.maxPerStageDescriptorStorageBuffers >= 10 && limits.maxPerStageDescriptorSamplers >= 17 &&
                        limits.maxPerStageDescriptorSampledImages >= 17)) {
            vfx_pass_.create(device_, kHdrFormat, gbuffer_.depthFormat(), kMaxFramesInFlight);
        } else {
            std::cout << "[Vulkan] Modo compatible: sin VFX Graph (la GPU no tiene los recursos por shader que pide)\n";
        }
        // Sprites y tilemaps 2D: igual, sobre la HDR con el depth de la escena.
        sprite_pass_.create(device_, kHdrFormat, gbuffer_.depthFormat(), kMaxFramesInFlight);
        // Fuego y humo volumetricos (y el mapa de quemado de la geometria).
        fire_pass_.create(device_, kHdrFormat, kMaxFramesInFlight);
        // Lluvia, nieve y rayos del sistema de ambiente (igual: sobre la HDR).
        precipitation_pass_.create(device_, kHdrFormat, gbuffer_.depthFormat(), kMaxFramesInFlight);
        // Estelas de las armas (sobre la HDR y en el buffer de distorsion).
        weapon_trail_pass_.create(device_, kHdrFormat, ParticlePass::kDistortionFormat, gbuffer_.depthFormat(), kMaxFramesInFlight);

        FullscreenPassDesc sky{};
        sky.fragment_shader = "sky_lut.frag.spv";
        sky.push_constant_size = sizeof(GpuSkyPush);
        sky.color_format = kHdrFormat;
        sky_lut_pass_.create(device_, sky);

        const std::array<Type, 4> ssgi_bindings = {
            Type::eUniformBuffer, Type::eCombinedImageSampler, Type::eCombinedImageSampler,
            Type::eCombinedImageSampler};
        FullscreenPassDesc ssgi{};
        ssgi.fragment_shader = "ssgi.frag.spv";
        ssgi.bindings = ssgi_bindings;
        ssgi.push_constant_size = sizeof(GpuSsgiPush);
        ssgi.color_format = kHdrFormat;

        // La GI ademas lee los dos cubos de la sonda (lo que no esta en
        // pantalla). Los demas pases que copian esta descripcion no.
        const std::array<Type, 6> gi_bindings = {
            Type::eUniformBuffer,        Type::eCombinedImageSampler,
            Type::eCombinedImageSampler, Type::eCombinedImageSampler,
            Type::eCombinedImageSampler, Type::eCombinedImageSampler};
        FullscreenPassDesc gi = ssgi;
        gi.bindings = gi_bindings;
        ssgi_pass_.create(device_, gi);
        createBakedGi();  // GI horneada (VulkanRendererBaked.cpp)

        // Casi los mismos recursos que la GI (camara, profundidad, normales e
        // imagen anterior, esta con mips), a resolucion completa, y la piramide
        // de profundidad minima que recorre el rayo.
        const std::array<Type, 5> ssr_bindings = {
            Type::eUniformBuffer,        Type::eCombinedImageSampler, Type::eCombinedImageSampler,
            Type::eCombinedImageSampler, Type::eCombinedImageSampler};
        FullscreenPassDesc ssr = ssgi;
        ssr.fragment_shader = "ssr.frag.spv";
        ssr.bindings = ssr_bindings;
        ssr_pass_.create(device_, ssr);
        ssr_pyramids_.create(device_);
        // (createRenderTargets ya corrio sin ellas: sus imagenes, ahora.)
        ssr_pyramids_.resize(device_, gbuffer_.depth());

        // Filtro espacial del SSR: camara + profundidad + reflejos de este
        // frame + normales (y rugosidad).
        FullscreenPassDesc ssr_resolve = ssgi;
        ssr_resolve.fragment_shader = "ssr_resolve.frag.spv";
        ssr_resolve_pass_.create(device_, ssr_resolve);

        // Filtro SVGF de la GI: acumulacion temporal y a trous.
        const std::array<Type, 8> temporal_bindings = {
            Type::eUniformBuffer,        Type::eCombinedImageSampler, Type::eCombinedImageSampler,
            Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eStorageImage,
            Type::eStorageImage,         Type::eStorageImage};
        ComputePassDesc temporal{};
        temporal.shader = "gi_temporal.comp.spv";
        temporal.bindings = temporal_bindings;
        temporal.push_constant_size = sizeof(GiTemporalPush);
        gi_temporal_pass_.create(device_, temporal);

        // Guia (profundidad y normal juntas a media resolucion), color y
        // varianza -> color y varianza.
        const std::array<Type, 5> atrous_bindings = {
            Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eCombinedImageSampler,
            Type::eStorageImage,         Type::eStorageImage};
        ComputePassDesc atrous{};
        atrous.shader = "gi_atrous.comp.spv";
        atrous.bindings = atrous_bindings;
        atrous.push_constant_size = sizeof(GiAtrousPush);
        gi_atrous_pass_.create(device_, atrous);

        const std::array<Type, 4> guide_bindings = {Type::eUniformBuffer, Type::eCombinedImageSampler,
                                                    Type::eCombinedImageSampler, Type::eStorageImage};
        ComputePassDesc guide{};
        guide.shader = "gi_guide.comp.spv";
        guide.bindings = guide_bindings;
        gi_guide_pass_.create(device_, guide);

        // Filtros del trazado de rayos (solo con rayos por hardware): sombras
        // (camara, profundidad, normales, mascara de este frame, historia ->
        // acumulada) y reflejos (temporal y a trous).
        if (device_.rayTracingSupported()) {
            // (+ movimiento del G-buffer y profundidad de la historia -> radio
            // de la penumbra por luz.)
            const std::array<Type, 9> shadow_temporal_bindings = {
                Type::eUniformBuffer,        Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eStorageImage,
                Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eStorageImage};
            ComputePassDesc shadow_temporal{};
            shadow_temporal.shader = "rt_shadow_temporal.comp.spv";
            shadow_temporal.bindings = shadow_temporal_bindings;
            shadow_temporal.push_constant_size = sizeof(GiTemporalPush);
            rt_shadow_temporal_pass_.create(device_, shadow_temporal);

            // Filtro espacial de la penumbra: camara, profundidad, normales,
            // historia (sin filtrar), radio -> acumulada y profundidad de la
            // historia.
            const std::array<Type, 7> shadow_spatial_bindings = {
                Type::eUniformBuffer,        Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eStorageImage,
                Type::eStorageImage};
            ComputePassDesc shadow_spatial{};
            shadow_spatial.shader = "rt_shadow_spatial.comp.spv";
            shadow_spatial.bindings = shadow_spatial_bindings;
            rt_shadow_spatial_pass_.create(device_, shadow_spatial);

            // Camara, profundidad, normales, reflejo de este frame, historia
            // (color y momentos) -> acumulado y momentos (+ movimiento del
            // G-buffer -> distancia filtrada y frames para el a trous).
            const std::array<Type, 10> reflection_temporal_bindings = {
                Type::eUniformBuffer,        Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                Type::eStorageImage,         Type::eStorageImage,         Type::eCombinedImageSampler,
                Type::eStorageImage};
            ComputePassDesc reflection_temporal{};
            reflection_temporal.shader = "rt_reflection_temporal.comp.spv";
            reflection_temporal.bindings = reflection_temporal_bindings;
            reflection_temporal.push_constant_size = sizeof(GiTemporalPush);
            rt_reflection_temporal_pass_.create(device_, reflection_temporal);

            const std::array<Type, 6> reflection_atrous_bindings = {
                Type::eUniformBuffer,        Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                Type::eCombinedImageSampler, Type::eStorageImage,         Type::eCombinedImageSampler};
            ComputePassDesc reflection_atrous{};
            reflection_atrous.shader = "rt_reflection_atrous.comp.spv";
            reflection_atrous.bindings = reflection_atrous_bindings;
            reflection_atrous.push_constant_size = sizeof(ReflectionAtrousPush);
            rt_reflection_atrous_pass_.create(device_, reflection_atrous);

            // Guias de Ray Reconstruction (path tracing en tiempo real): camara
            // y G-buffer -> albedo difuso, especular y normal con rugosidad.
            const std::array<Type, 9> guides_bindings = {
                Type::eUniformBuffer,        Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                Type::eCombinedImageSampler, Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                Type::eStorageImage,         Type::eStorageImage,         Type::eStorageImage};
            ComputePassDesc guides{};
            guides.shader = "rt_rr_guides.comp.spv";
            guides.bindings = guides_bindings;
            rr_guides_pass_.create(device_, guides);
        }

        FullscreenPassDesc shafts{};
        shafts.fragment_shader = "light_shafts.frag.spv";
        shafts.bindings = two_textures;
        shafts.push_constant_size = sizeof(GpuLightShaftPush);
        shafts.color_format = kHdrFormat;
        light_shaft_pass_.create(device_, shafts);

        const std::array<Type, 4> camera_fx_bindings = {Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                                                        Type::eCombinedImageSampler, Type::eCombinedImageSampler};
        FullscreenPassDesc camera_fx{};
        camera_fx.fragment_shader = "camera_fx.frag.spv";
        camera_fx.bindings = camera_fx_bindings;
        camera_fx.push_constant_size = sizeof(GpuCameraFxPush);
        camera_fx.color_format = kHdrFormat;
        camera_fx_pass_.create(device_, camera_fx);
        const std::array<Type, 1> dof_tiles_bindings = {Type::eCombinedImageSampler};
        FullscreenPassDesc dof_tiles{};
        dof_tiles.fragment_shader = "dof_tiles.frag.spv";
        dof_tiles.bindings = dof_tiles_bindings;
        dof_tiles.push_constant_size = sizeof(GpuCameraFxPush);
        dof_tiles.color_format = vk::Format::eR16Sfloat;
        dof_tiles.filter = vk::Filter::eNearest;
        dof_tiles_pass_.create(device_, dof_tiles);

        const std::array<Type, 4> taa_bindings = {Type::eCombinedImageSampler, Type::eCombinedImageSampler,
                                                  Type::eCombinedImageSampler, Type::eCombinedImageSampler};
        FullscreenPassDesc taa{};
        taa.fragment_shader = "taa.frag.spv";
        taa.bindings = taa_bindings;
        taa.push_constant_size = sizeof(GpuTaaPush);
        taa.color_format = kHdrFormat;
        taa_pass_.create(device_, taa);

        const std::array<Type, 2> motion_bindings = {Type::eCombinedImageSampler, Type::eCombinedImageSampler};
        FullscreenPassDesc motion{};
        motion.fragment_shader = "upscaler_motion.frag.spv";
        motion.bindings = motion_bindings;
        motion.push_constant_size = sizeof(core::Mat4);
        motion.color_format = GBuffer::kVelocityFormat;
        upscaler_motion_pass_.create(device_, motion);

        // Mascara reactiva de FSR 3: el alfa de la imagen HDR a un R8.
        FullscreenPassDesc reactive{};
        reactive.fragment_shader = "upscaler_reactive.frag.spv";
        reactive.bindings = one_texture;
        reactive.push_constant_size = sizeof(Vec4);
        reactive.color_format = kReactiveFormat;
        upscaler_reactive_pass_.create(device_, reactive);

        FullscreenPassDesc easu{};
        easu.fragment_shader = "fsr_easu.frag.spv";
        easu.bindings = one_texture;
        easu.push_constant_size = sizeof(GpuEasuPush);
        easu.color_format = kHdrFormat;
        easu_pass_.create(device_, easu);

        FullscreenPassDesc rcas{};
        rcas.fragment_shader = "fsr_rcas.frag.spv";
        rcas.bindings = one_texture;
        rcas.push_constant_size = sizeof(GpuRcasPush);
        rcas.color_format = kHdrFormat;
        rcas.filter = vk::Filter::eNearest;
        rcas_pass_.create(device_, rcas);

        FullscreenPassDesc easu_ldr = easu;
        easu_ldr.fragment_shader = "fsr_easu_ldr.frag.spv";
        easu_ldr.color_format = kLdrFormat;
        easu_ldr_pass_.create(device_, easu_ldr);
        FullscreenPassDesc rcas_ldr = rcas;
        rcas_ldr.fragment_shader = "fsr_rcas_ldr.frag.spv";
        rcas_ldr.color_format = kLdrFormat;
        rcas_ldr_pass_.create(device_, rcas_ldr);

        const std::array<Type, 2> histogram_bindings = {Type::eCombinedImageSampler,
                                                        Type::eStorageBuffer};
        ComputePassDesc histogram{};
        histogram.shader = "exposure_histogram.comp.spv";
        histogram.bindings = histogram_bindings;
        histogram_pass_.create(device_, histogram);

        const std::array<Type, 2> average_bindings = {Type::eStorageBuffer,
                                                      Type::eStorageBuffer};
        ComputePassDesc average{};
        average.shader = "exposure_average.comp.spv";
        average.bindings = average_bindings;
        average.push_constant_size = sizeof(GpuExposurePush);
        exposure_average_pass_.create(device_, average);
    }

    times.mark("liquidos, particulas y pantalla completa");
    sky_lut_.create(device_, kSkyLutExtent, kHdrFormat,
                    vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
                    vk::ImageAspectFlagBits::eColor);
    ibl_probe_.create(device_, sky_lut_);
    air_volume_.create(device_, kMaxFramesInFlight);
    createTransparentFog();  // v3-transparentes: tras la sonda (lee su irradiancia) y el volumen del aire
    reflection_probe_.create(device_);
    clouds_.create(device_, kMaxFramesInFlight);
    fire_volumes_.create(device_, kMaxFramesInFlight, kHdrFormat, transparent_fog_.setLayout());
    terrain_pass_.setKeepCpuCopy(device_.rayTracingSupported());
    foliage_pass_.setKeepCpuCopy(device_.rayTracingSupported());
    if (device_.rayTracingSupported()) {
        ray_tracing_.create(device_);
        if (rayTracingWanted()) ray_tracing_.prepare();
    }
    times.mark("cielo, nubes y rayos");

    // --- Mapa de lluvia (mismo formato que las sombras: lo dibuja su pipeline) ---
    rain_map_.create(device_, vk::Extent2D{kRainMapSize, kRainMapSize}, shadow_map_.format(),
                     vk::ImageUsageFlagBits::eDepthStencilAttachment |
                         vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                         vk::ImageUsageFlagBits::eTransferSrc,
                     vk::ImageAspectFlagBits::eDepth);
    {
        // Hasta dibujarlo: vacio (profundidad maxima) y ya como textura.
        const vk::Image image = *rain_map_.handle();
        device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
            const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
            vk::ImageMemoryBarrier2 barrier{};
            barrier.dstStageMask = vk::PipelineStageFlagBits2::eTransfer;
            barrier.dstAccessMask = vk::AccessFlagBits2::eTransferWrite;
            barrier.oldLayout = vk::ImageLayout::eUndefined;
            barrier.newLayout = vk::ImageLayout::eTransferDstOptimal;
            barrier.image = image;
            barrier.subresourceRange = range;
            pipelineBarrier(cmd, barrier);
            cmd.clearDepthStencilImage(image, vk::ImageLayout::eTransferDstOptimal,
                                       vk::ClearDepthStencilValue{1.0f, 0}, range);
            barrier.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
            barrier.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
            barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
            barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
            barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
            barrier.newLayout = compat::depthReadOnlyLayout();
            pipelineBarrier(cmd, barrier);
        });

        vk::SamplerCreateInfo sampler_info{};
        sampler_info.magFilter = vk::Filter::eNearest;
        sampler_info.minFilter = vk::Filter::eNearest;
        sampler_info.mipmapMode = vk::SamplerMipmapMode::eNearest;
        sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
        rain_sampler_ = vk::raii::Sampler(device_.handle(), sampler_info);
    }

    // Oclusion del cielo desde arriba y autoenfoque suave.
    createSkyMap();
    createDofFocus();

    // Decals: atlas de sus imagenes (vacio: un ficticio blanco) y muestreo con mips.
    {
        const std::uint8_t white[4] = {255, 255, 255, 255};
        decal_white_.create(device_, 1, 1, white);
        const bool compat = device_.compatMode();
        decal_atlas_.create(device_, compat ? kCompatDecalAtlasLayerSize : kDecalAtlasLayerSize,
                            compat ? kCompatDecalAtlasMaxLayers : kDecalAtlasMaxLayers);
        decal_layers_ = {};
        vk::SamplerCreateInfo sampler_info{};
        sampler_info.magFilter = vk::Filter::eLinear;
        sampler_info.minFilter = vk::Filter::eLinear;
        sampler_info.mipmapMode = vk::SamplerMipmapMode::eLinear;
        sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.maxLod = VK_LOD_CLAMP_NONE;
        // Anisotropico y sesgo de mips de los modelos (applyTextureFiltering
        // lo rehace al cambiar): los decals de suelo se ven en angulo.
        gfx::applyTextureFiltering(sampler_info, device_.physicalDevice(), applied_texture_filtering_);
        decal_sampler_ = vk::raii::Sampler(device_.handle(), sampler_info);
    }

    times.mark("lluvia y decals");
    pipelines.finish();
    times.mark("esperar a los pipelines");
    // Los shaders ya estan: fuera la pantalla de arranque (antes de los
    // objetos de cada frame, que cuentan las imagenes de la swapchain).
    finishSplash();

    createUniformBuffers();
    createDescriptors();
    createCommandObjects();
    createSyncObjects();

    // Los pipelines de este arranque quedan en disco para el siguiente.
    times.mark("lo de cada frame");
    device_.setPipelineCallback(nullptr);
    std::ofstream(count_file) << std::max<std::uint32_t>(device_.pipelinesCreated() - first, 1);
    device_.runTask([device = &device_] { device->savePipelineCache(); });
    report(1.0f, "Listo");
    loading_callback_ = nullptr;

    if (!device_.compatMode()) surface_builder_ = std::make_shared<SurfaceShaderBuilder>(device_, skinned_pass_);
    initialized_ = true;
    std::cout << "[Vulkan] Renderizador diferido listo\n";
}

void VulkanRenderer::shutdown() {
    if (!initialized_) {
        return;
    }

    finishModelJobs();
    if (surface_builder_) surface_builder_->close();  // (sus trabajos usan la pasada de los modelos)
    surface_builder_.reset();
    clearPsxMeshes();
    if (psx_warmup_) preparePsx(true);  // sus hilos usan las pasadas
    device_.waitIdle();

    // VR: la sesion usa el dispositivo; se cierra antes.
    xr_.shutdown();
    // FSR 3 y DLSS tambien (sus recursos son del dispositivo).
    fsr3_.destroy();
    dlss_.shutdown();
    upscaler_motion_ = VulkanImage{};
    upscaler_reactive_ = VulkanImage{};
    for (VulkanImage& image : xr_staging_) image = VulkanImage{};

    releaseVirtualModels();
    virtual_geometry_.destroy();
    skinned_models_.clear();
    retired_models_.clear();
    rt_tree_albedo_.reset();
    render_textures_.clear();
    retired_render_textures_.clear();
    actor_draws_.clear();
    draw_lites_.clear();
    persistent_actors_.reset();
    actor_lists_persistent_ = false;
    gpu_culling_.destroy();
    gpu_profiler_.destroy();

    render_finished_.clear();
    in_flight_fences_.clear();
    image_available_.clear();
    parallel_commands_.destroy();
    command_buffers_.clear();
    command_pool_ = nullptr;

    exposure_average_sets_.clear();
    histogram_sets_.clear();
    light_shaft_sets_.clear();
    camera_fx_sets_.clear();
    dof_tiles_sets_.clear();
    taa_sets_.clear();
    upscaler_motion_sets_.clear();
    upscaler_reactive_sets_.clear();
    easu_sets_.clear();
    rcas_sets_.clear();
    outline_sets_.clear();
    game_outline_sets_.clear();
    gi_atrous_sets_.clear();
    gi_temporal_sets_.clear();
    gi_guide_sets_.clear();
    gi_filter_pool_ = nullptr;
    ssr_resolve_sets_.clear();
    ssr_sets_.clear();
    ssgi_sets_.clear();
    composite_sets_.clear();
    early_composite_sets_.clear();
    early_easu_sets_.clear();
    early_histogram_sets_.clear();
    early_rcas_sets_.clear();
    early_pool_ = nullptr;
    bloom_up_sets_.clear();
    bloom_down_sets_.clear();
    ssao_sets_.clear();
    // Antes que su pool: si no, su destructor los libera sobre un pool (y un
    // dispositivo) ya destruidos y el motor revienta al cerrar.
    post_pool_ = nullptr;
    post_process_sets_.clear();
    lighting_sets_.clear();
    descriptor_pool_ = nullptr;
    mesh_draw_sets_.clear();
    mesh_draw_pool_ = nullptr;
    mesh_draw_buffers_.clear();
    skin_sets_.clear();
    skin_pool_ = nullptr;
    destroyMorphResources();
    glass_sets_.clear();
    glass_pool_ = nullptr;

    for (VulkanBuffer& buffer : bone_buffers_) {
        buffer.destroy();
    }
    bone_buffers_.clear();
    for (VulkanBuffer& buffer : surface_param_buffers_) {
        buffer.destroy();
    }
    surface_param_buffers_.clear();
    for (VulkanBuffer& buffer : exposure_readback_) {
        buffer.destroy();
    }
    exposure_readback_.clear();
    exposure_buffer_.destroy();
    histogram_buffer_.destroy();
    drawn_report_buffer_.destroy();
    for (VulkanBuffer& buffer : local_shadow_buffers_) {
        buffer.destroy();
    }
    for (VulkanBuffer& buffer : shadow_buffers_) {
        buffer.destroy();
    }
    for (VulkanBuffer& buffer : light_buffers_) {
        buffer.destroy();
    }
    destroyLightClusterBuffers();
    for (VulkanBuffer& buffer : fog_volume_buffers_) {
        buffer.destroy();
    }
    fog_volume_buffers_.clear();
    for (VulkanBuffer& buffer : camera_buffers_) {
        buffer.destroy();
    }
    for (VulkanBuffer& buffer : composite_buffers_) {
        buffer.destroy();
    }
    composite_buffers_.clear();
    destroyPsx();
    local_shadow_buffers_.clear();
    shadow_buffers_.clear();
    light_buffers_.clear();
    camera_buffers_.clear();

    exposure_average_pass_.destroy();
    histogram_pass_.destroy();
    light_shaft_pass_.destroy();
    camera_fx_pass_.destroy();
    dof_tiles_pass_.destroy();
    taa_pass_.destroy();
    upscaler_motion_pass_.destroy();
    upscaler_reactive_pass_.destroy();
    easu_pass_.destroy();
    rcas_pass_.destroy();
    easu_ldr_pass_.destroy();
    rcas_ldr_pass_.destroy();
    rt_shadow_temporal_sets_.clear();
    rt_shadow_spatial_sets_.clear();
    rt_reflection_temporal_sets_.clear();
    rt_reflection_atrous_sets_.clear();
    rr_guides_sets_.clear();
    rr_guides_pool_ = nullptr;
    rr_guides_pass_.destroy();
    rt_filter_pool_ = nullptr;
    rt_shadow_temporal_pass_.destroy();
    rt_shadow_spatial_pass_.destroy();
    rt_reflection_temporal_pass_.destroy();
    rt_reflection_atrous_pass_.destroy();
    gi_atrous_pass_.destroy();
    gi_temporal_pass_.destroy();
    gi_guide_pass_.destroy();
    ssr_resolve_pass_.destroy();
    ssr_pass_.destroy();
    ssr_pyramids_.destroy();
    ssgi_pass_.destroy();
    destroyBakedGi();
    sky_lut_pass_.destroy();
    destroyOutputResources();
    composite_pass_.destroy();
    outline_pass_.destroy();
    game_outline_pass_.destroy();
    overlay_pass_.destroy();
    debug_overlay_pass_.destroy();
    world_ui_pass_.destroy();
    video_textures_.destroy();
    particle_pass_.destroy();
    vfx_pass_.destroy();
    sprite_pass_.destroy();
    fire_pass_.destroy();
    fire_volumes_.destroy();
    precipitation_pass_.destroy();
    weapon_trail_pass_.destroy();
    bloom_up_pass_.destroy();
    bloom_down_pass_.destroy();
    ssao_pass_.destroy();
    gtao_pass_.destroy();
    terrain_pass_.destroy();
    voxel_pass_.destroy();
    foliage_pass_.destroy();
    fluid_pass_.destroy();
    water_solid_pipeline_ = nullptr;
    water_pass_.destroy();
    water_sight_.destroy();
    surface_pipelines_.clear();
    surface_transparent_.clear();
    surface_shadow_pipelines_.clear();
    skinned_pass_.destroy();
    post_process_pass_.destroy();
    lighting_pass_.destroy();
    local_shadow_maps_.destroy();
    shadow_map_.destroy();
    for (VulkanImage& level : bloom_levels_) {
        level.destroy();
    }
    light_shafts_.destroy();
    distortion_.destroy();
    camera_fx_source_.destroy();
    dof_tiles_.destroy();
    gi_image_.destroy();
    gi_raw_.destroy();
    gi_guide_.destroy();
    path_tracing_accumulation_.destroy();
    rr_diffuse_albedo_.destroy();
    rr_specular_albedo_.destroy();
    rr_normal_roughness_.destroy();
    gi_history_.destroy();
    gi_temporal_.destroy();
    gi_variance_.destroy();
    gi_moments_.destroy();
    gi_moments_history_.destroy();
    for (std::uint32_t i = 0; i < 2; ++i) {
        gi_filter_[i].destroy();
        gi_filter_variance_[i].destroy();
    }
    ssr_image_.destroy();
    ssr_raw_.destroy();
    rt_shadow_mask_.destroy();
    rt_shadow_accum_.destroy();
    rt_shadow_history_.destroy();
    rt_shadow_depth_history_.destroy();
    rt_shadow_penumbra_.destroy();
    rt_reflection_temporal_.destroy();
    rt_reflection_moments_.destroy();
    rt_reflection_history_.destroy();
    rt_reflection_moments_history_.destroy();
    rt_reflection_filter_.destroy();
    rt_reflection_aux_.destroy();
    probe_capture_.destroy();
    for (VulkanBuffer& buffer : weather_buffers_) {
        buffer.destroy();
    }
    weather_buffers_.clear();
    decal_atlas_.destroy();
    decal_layers_ = {};
    for (VulkanBuffer& buffer : decal_buffers_) buffer.destroy();
    decal_buffers_.clear();
    decal_loads_ = {};  // (las que sigan en un hilo se sueltan al acabar)
    decal_texture_paths_ = {};
    decal_white_.destroy();
    close_detail_.destroy();
    decal_sampler_ = nullptr;
    decals_.clear();
    rain_sampler_ = nullptr;
    rain_map_.destroy();
    for (LensProbe& probe : lens_probes_) probe.texels.destroy();
    lens_probes_.clear();
    rain_map_ready_ = false;
    sky_map_terrain_.destroy();
    sky_map_scene_.destroy();
    sky_map_drawn_ = false;
    dof_focus_sets_.clear();
    dof_focus_pool_ = nullptr;
    for (VulkanBuffer& buffer : dof_focus_buffers_) buffer.destroy();
    dof_focus_buffers_.clear();
    dof_focus_pass_.destroy();
    ray_tracing_.destroy();
    environment_.destroy();
    clouds_.destroy();
    reflection_probe_.destroy();
    destroyTransparents();  // v3-transparentes
    air_volume_.destroy();
    ibl_probe_.destroy();
    sky_lut_.destroy();
    ssao_image_.destroy();
    volumetric_image_.destroy();
    ldr_color_.destroy();
    outline_mask_.destroy();
    pick_ids_.destroy();
    ui_textures_.clear();
    for (VulkanImage& image : view_images_) image.destroy();
    for (VulkanBuffer& buffer : pick_buffers_) buffer.destroy();
    pick_buffers_.clear();
    glass_source_.destroy();
    glass_surface_.destroy();
    glass_depth_.destroy();
    glass_reflection_.destroy();
    water_depth_.destroy();
    upscale_target_.destroy();
    upscaled_color_.destroy();
    early_ldr_.destroy();
    early_upscaled_.destroy();
    taa_history_.destroy();
    xr_eye1_.taa_history.destroy();
    xr_eye1_.gi_history.destroy();
    xr_eye1_.gi_moments_history.destroy();
    xr_eye1_.rt_shadow_history.destroy();
    xr_eye1_.rt_shadow_depth_history.destroy();
    xr_eye1_.rt_reflection_history.destroy();
    xr_eye1_.rt_reflection_moments_history.destroy();
    output_depth_.destroy();
    scene_color_.destroy();
    gbuffer_.destroy();

    swapchain_.shutdown();
    xr::XrSystem::setQueueMutex(nullptr);
    device_.shutdown();
    surface_.shutdown();
    instance_.shutdown();

    current_frame_ = 0;
    frame_count_ = 0;
    triangle_count_ = 0;
    framebuffer_resized_ = false;
    local_shadow_layout_ready_ = false;
    local_shadows_.invalidate();
    probe_face_ = -1;
    probe_ready_ = false;
    probe_fade_ = 1.0f;
    probe_finish_pending_ = false;
    initialized_ = false;

    std::cout << "[Vulkan] Recursos liberados\n";
}

void VulkanRenderer::createUniformBuffers() {
    camera_buffers_.resize(kMaxFramesInFlight);
    composite_buffers_.resize(kMaxFramesInFlight);
    light_buffers_.resize(kMaxFramesInFlight);
    shadow_buffers_.resize(kMaxFramesInFlight);
    local_shadow_buffers_.resize(kMaxFramesInFlight);

    // Memoria visible y coherente: se escribe directamente cada frame sin
    // necesidad de staging ni de invalidar rangos.
    const vk::MemoryPropertyFlags host_visible =
        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;

    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        camera_buffers_[i].create(device_, sizeof(GpuCamera),
                                  vk::BufferUsageFlagBits::eUniformBuffer, host_visible);
        composite_buffers_[i].create(device_, sizeof(GpuCompositeSettings),
                                     vk::BufferUsageFlagBits::eUniformBuffer, host_visible);
        light_buffers_[i].create(device_, sizeof(GpuLights),
                                 vk::BufferUsageFlagBits::eUniformBuffer, host_visible);
        shadow_buffers_[i].create(device_, sizeof(GpuShadows),
                                  vk::BufferUsageFlagBits::eUniformBuffer, host_visible);
        local_shadow_buffers_[i].create(device_, sizeof(GpuLocalShadows),
                                        vk::BufferUsageFlagBits::eUniformBuffer, host_visible);
    }
    createLightClusterBuffers();
    createPsxBuffers();
    fog_volume_buffers_.resize(kMaxFramesInFlight);
    for (VulkanBuffer& buffer : fog_volume_buffers_) {
        buffer.create(device_, sizeof(GpuFogVolumes), vk::BufferUsageFlagBits::eUniformBuffer, host_visible);
        const GpuFogVolumes none{};
        buffer.write(&none, sizeof(none));
    }
    weather_buffers_.resize(kMaxFramesInFlight);
    for (VulkanBuffer& buffer : weather_buffers_) {
        buffer.create(device_, sizeof(GpuWeather), vk::BufferUsageFlagBits::eUniformBuffer,
                      host_visible);
        const GpuWeather dry{};
        buffer.write(&dry, sizeof(dry));
    }
    // Decals (GpuDecalBuffer): sin ninguno hasta el primer frame (cabecera a cero).
    decal_buffers_.resize(kMaxFramesInFlight);
    for (VulkanBuffer& buffer : decal_buffers_) {
        buffer.create(device_, kDecalBufferBytes, vk::BufferUsageFlagBits::eStorageBuffer, host_visible);
        const GpuDecalHeader none{};
        buffer.write(&none, sizeof(none));
    }

    // --- Auto-exposicion ---
    // Histograma y estado en memoria de la GPU (los atomicos sobre memoria
    // visible desde la CPU irian por el bus PCIe). Ambos empiezan a cero: el
    // estado con `initialized` = 0 hace que el primer frame no tenga
    // transicion.
    const std::array<std::uint32_t, 256> empty_histogram{};
    histogram_buffer_ = VulkanBuffer::createDeviceLocal(
        device_, empty_histogram.data(), sizeof(empty_histogram),
        vk::BufferUsageFlagBits::eStorageBuffer);

    const GpuExposureState initial_exposure{};
    exposure_buffer_ = VulkanBuffer::createDeviceLocal(
        device_, &initial_exposure, sizeof(initial_exposure),
        vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferSrc);

    exposure_readback_.resize(kMaxFramesInFlight);
    lens_probes_.resize(kMaxFramesInFlight);
    for (LensProbe& probe : lens_probes_) {
        probe.texels.create(device_, sizeof(float) * kLensProbe * kLensProbe, vk::BufferUsageFlagBits::eTransferDst, host_visible);
    }
    for (VulkanBuffer& buffer : exposure_readback_) {
        buffer.create(device_, sizeof(GpuExposureState), vk::BufferUsageFlagBits::eTransferDst,
                      host_visible);
        // Hasta la primera copia no hay nada que mostrar.
        const GpuExposureState empty{};
        buffer.write(&empty, sizeof(empty));
    }

    // Capacidad inicial de los huesos; ensureBoneCapacity() la amplia si la
    // escena necesita mas.
    bone_buffers_.resize(kMaxFramesInFlight);
    for (VulkanBuffer& buffer : bone_buffers_) {
        buffer.create(device_, sizeof(core::Mat4) * 256, vk::BufferUsageFlagBits::eStorageBuffer,
                      host_visible);
    }
    surface_param_buffers_.resize(kMaxFramesInFlight);
    surface_param_used_.assign(kMaxFramesInFlight, 0);
    for (VulkanBuffer& buffer : surface_param_buffers_) {
        buffer.create(device_, sizeof(core::Vec4) * SkinnedPass::kSurfaceParamCount * kMaxSurfaceParamBlocks,
                      vk::BufferUsageFlagBits::eStorageBuffer, host_visible);
    }
}

void VulkanRenderer::writeDecalTextureDescriptors(int frame) {
    // El atlas (binding 4; cambia de imagen al crecer) y el buffer de los
    // decals de cada hueco (binding 9).
    const vk::DescriptorImageInfo atlas_info{*decal_sampler_, decal_atlas_.view(), vk::ImageLayout::eShaderReadOnlyOptimal};
    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        if (frame >= 0 && static_cast<std::uint32_t>(frame) != i) continue;
        if (i >= skin_sets_.size()) break;
        vk::WriteDescriptorSet write{};
        write.dstSet = *skin_sets_[i];
        write.dstBinding = 4;
        write.dstArrayElement = 0;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(atlas_info);
        device_.handle().updateDescriptorSets(write, nullptr);
        if (i < decal_buffers_.size() && decal_buffers_[i].isValid()) {
            const vk::DescriptorBufferInfo buffer_info{*decal_buffers_[i].handle(), 0, VK_WHOLE_SIZE};
            vk::WriteDescriptorSet buffer_write{};
            buffer_write.dstSet = *skin_sets_[i];
            buffer_write.dstBinding = SkinnedPass::kDecalBufferBinding;
            buffer_write.descriptorType = vk::DescriptorType::eStorageBuffer;
            buffer_write.setBufferInfo(buffer_info);
            device_.handle().updateDescriptorSets(buffer_write, nullptr);
        }
    }
}

int VulkanRenderer::loadDecalTexture(const std::filesystem::path& file) {
    if (!initialized_ || file.empty()) {
        return -1;
    }
    std::error_code error;
    const std::filesystem::path key = std::filesystem::weakly_canonical(file, error);
    for (std::uint32_t slot = 0; slot < kMaxDecalTextures; ++slot) {
        if (decal_texture_paths_[slot] != key) continue;
        // La misma ruta con otra imagen (se guardo encima, o se reabrio el
        // proyecto): se relee en su capa. Quien pide la ranura la guarda
        // (RenderSync), asi que esto solo se mira al volver a pedirla.
        const std::filesystem::file_time_type stamp = vfs::last_write_time(file, error);
        if (!error && stamp != decal_texture_stamps_[slot] && !decal_loads_[slot]) {
            std::cout << "[Vulkan] Textura de decal cambiada en disco: " << file.filename().string() << "\n";
            startDecalTextureLoad(slot, file, /*reload=*/true);
        }
        return static_cast<int>(slot);
    }
    const std::uint32_t slots = std::min(kMaxDecalTextures, decal_atlas_.maxLayers());
    std::uint32_t slot = 0;
    while (slot < slots && !decal_texture_paths_[slot].empty()) ++slot;
    if (slot == slots) {
        std::cerr << "[Vulkan] Sin ranuras para mas texturas de decal (maximo " << slots << ")\n";
        return -1;
    }
    if (!vfs::is_regular_file(file, error)) {  // vfs: tambien la del paquete (modo directo)
        std::cerr << "[Vulkan] No se pudo leer la textura de decal " << file.string() << "\n";
        return -1;
    }
    // La lectura (stbi), en un hilo de streaming: antes paraba el hilo
    // principal (un PNG grande, decenas de ms). La ranura queda apartada (su
    // ruta) y va sin imagen hasta que adoptDecalTextures la sube al atlas.
    decal_texture_paths_[slot] = key;
    decal_layers_[slot] = 0;
    startDecalTextureLoad(slot, file, /*reload=*/false);
    if (VulkanDevice::debugLog()) {
        std::cout << "[Vulkan] Textura de decal " << file.filename().string() << " en la ranura " << slot
                  << " (cargandose)\n";
    }
    return static_cast<int>(slot);
}

void VulkanRenderer::startDecalTextureLoad(std::uint32_t slot, const std::filesystem::path& file, bool reload) {
    std::error_code error;
    decal_texture_stamps_[slot] = vfs::last_write_time(file, error);
    auto load = std::make_shared<DecalTextureLoad>();
    load->reload = reload;
    decal_loads_[slot] = load;
    device_.runStreamingTask([load, file]() {
        try {
            int width = 0;
            int height = 0;
            int channels = 0;
            // Del paquete del juego o del disco (vfs).
            std::vector<std::uint8_t> bytes;
            stbi_uc* pixels = vfs::readFile(file, bytes) && !bytes.empty() && bytes.size() <= 0x7FFFFFFFu
                                  ? stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height,
                                                          &channels, 4)
                                  : nullptr;
            if (pixels == nullptr) {
                load->state.store(2, std::memory_order_release);
                return;
            }
            try {
                load->width = static_cast<std::uint32_t>(width);
                load->height = static_cast<std::uint32_t>(height);
                load->pixels.assign(pixels, pixels + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
            } catch (...) {
                stbi_image_free(pixels);
                throw;
            }
            stbi_image_free(pixels);
            load->state.store(1, std::memory_order_release);
        } catch (const std::exception& e) {
            std::cerr << "[Vulkan] Textura de decal: " << e.what() << "\n";
            load->state.store(2, std::memory_order_release);
        }
    });
}

void VulkanRenderer::adoptDecalTextures() {
    for (std::uint32_t slot = 0; slot < kMaxDecalTextures; ++slot) {
        const std::shared_ptr<DecalTextureLoad>& load = decal_loads_[slot];
        if (!load) continue;
        const int state = load->state.load(std::memory_order_acquire);
        if (state == 0) continue;
        if (state == 2 && load->reload) {
            // Releyendo (a medio guardar en disco, p. ej.): se queda la de
            // antes; la fecha se olvida para volver a probar la proxima vez.
            std::cerr << "[Vulkan] No se pudo releer la textura de decal " << decal_texture_paths_[slot].string() << "\n";
            decal_texture_stamps_[slot] = {};
        } else if (state == 2) {
            std::cerr << "[Vulkan] No se pudo leer la textura de decal " << decal_texture_paths_[slot].string() << "\n";
            decal_texture_paths_[slot].clear();  // la ranura vuelve a estar libre (sin imagen)
            decal_layers_[slot] = 0;
        } else if (load->reload && decal_layers_[slot] > 0) {
            // Encima de su capa (la barrera espera a los frames que la leen).
            try {
                decal_atlas_.replace(device_, static_cast<std::uint32_t>(decal_layers_[slot] - 1), load->width,
                                     load->height, load->pixels.data());
            } catch (const std::exception& e) {
                std::cerr << "[Vulkan] Textura de decal al atlas: " << e.what() << "\n";
            }
        } else {
            // A su capa del atlas, sin esperar a la GPU: el envio va delante
            // de este frame en la cola. Si el atlas crecio (otra imagen), el
            // set de cada hueco se reescribe cuando le toca (drawFrame, con su
            // fence esperada); la imagen anterior vive hasta que acaba el envio.
            const vk::ImageView before = decal_atlas_.view();
            int layer = -1;
            try {
                layer = decal_atlas_.add(device_, load->width, load->height, load->pixels.data());
            } catch (const std::exception& e) {
                std::cerr << "[Vulkan] Textura de decal al atlas: " << e.what() << "\n";
            }
            decal_layers_[slot] = layer + 1;
            if (decal_atlas_.view() != before) decal_sets_dirty_ = (1u << kMaxFramesInFlight) - 1u;
        }
        decal_loads_[slot].reset();
    }
}

void VulkanRenderer::createDescriptors() {
    // Por frame: camara (geometria), camara + luces + cascadas + sombras
    // locales (iluminacion), y los muestreadores del G-buffer mas los mapas de
    // sombras.
    std::array<vk::DescriptorPoolSize, 3> pool_sizes{};
    pool_sizes[0].type = vk::DescriptorType::eUniformBuffer;
    pool_sizes[0].descriptorCount = kMaxFramesInFlight * 6;  // (+ el pipeline PSX)
    // Irradiancia del IBL (armonicos esfericos) y las luces por clusteres
    // (cabecera + luces y listas), por frame.
    pool_sizes[2].type = vk::DescriptorType::eStorageBuffer;
    pool_sizes[2].descriptorCount = kMaxFramesInFlight * 3;
    pool_sizes[1].type = vk::DescriptorType::eCombinedImageSampler;
    // Destinos de color del G-buffer + profundidad + cascadas + focos +
    // puntuales + SSAO + cielo. +1 mas por frame para la imagen que lee el
    // FXAA.
    // (+ entorno y LUT de la BRDF del IBL, + la GI, + el SSR, + los dos cubos
    // de la sonda.)
    // (+ las nubes, + el mapa de entorno HDR.)
    // (+ la luz volumetrica, + la sombra de las nubes.)
    // (+ las cascadas sin comparacion para las sombras suaves.)
    // (+ las sombras por rayos de las luces locales.)
    // (+ los dos mapas de la oclusion del cielo vista desde arriba.)
    // (+ el array de cubos de las sondas colocadas, binding 31.)
    // (+ la sombra del sol de las plantas, binding 32.)
    // (+ los reflejos por rayos del barniz, binding 34, y la guia de la GI, 35.)
    pool_sizes[1].descriptorCount = kMaxFramesInFlight * (GBuffer::kColorAttachmentCount + 25);

    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    pool_info.maxSets = kMaxFramesInFlight * 2;
    pool_info.setPoolSizes(pool_sizes);

    descriptor_pool_ = vk::raii::DescriptorPool(device_.handle(), pool_info);

    const std::vector<vk::DescriptorSetLayout> lighting_layouts(
        kMaxFramesInFlight, *lighting_pass_.descriptorSetLayout());

    vk::DescriptorSetAllocateInfo lighting_alloc{};
    lighting_alloc.descriptorPool = *descriptor_pool_;
    lighting_alloc.setSetLayouts(lighting_layouts);
    lighting_sets_ = vk::raii::DescriptorSets(device_.handle(), lighting_alloc);

    const std::vector<vk::DescriptorSetLayout> post_process_layouts(
        kMaxFramesInFlight, *post_process_pass_.descriptorSetLayout());

    vk::DescriptorSetAllocateInfo post_process_alloc{};
    post_process_alloc.descriptorPool = *descriptor_pool_;
    post_process_alloc.setSetLayouts(post_process_layouts);
    post_process_sets_ = vk::raii::DescriptorSets(device_.handle(), post_process_alloc);

    // --- Modelos con esqueleto: camara + storage buffer de huesos ---
    // Pool propio: el set de huesos se reescribe cuando su buffer crece.
    // (+ la lluvia: mapa y parametros.)
    // (+ el atlas de lightmaps y sus registros: bindings 7 y 8.)
    const std::array<vk::DescriptorPoolSize, 3> skin_sizes = {
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, kMaxFramesInFlight * 3},  // camara, clima, PSX
        // (+ los decals: su storage buffer, binding 9, y su atlas, binding 4.)
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, kMaxFramesInFlight * 4},
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler,
                               // lluvia, atlas de decals, quemado, lightmaps, detalle de cerca
                               kMaxFramesInFlight * (1 + 1 + 1 + 1 + 1)}};

    vk::DescriptorPoolCreateInfo skin_pool_info{};
    skin_pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    skin_pool_info.maxSets = kMaxFramesInFlight;
    skin_pool_info.setPoolSizes(skin_sizes);
    skin_pool_ = vk::raii::DescriptorPool(device_.handle(), skin_pool_info);

    const std::vector<vk::DescriptorSetLayout> skin_layouts(kMaxFramesInFlight,
                                                            *skinned_pass_.frameSetLayout());
    vk::DescriptorSetAllocateInfo skin_alloc{};
    skin_alloc.descriptorPool = *skin_pool_;
    skin_alloc.setSetLayouts(skin_layouts);
    skin_sets_ = vk::raii::DescriptorSets(device_.handle(), skin_alloc);

    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        vk::DescriptorBufferInfo camera_info{};
        camera_info.buffer = *camera_buffers_[i].handle();
        camera_info.range = sizeof(GpuCamera);

        vk::WriteDescriptorSet write{};
        write.dstSet = *skin_sets_[i];
        write.dstBinding = 0;
        write.descriptorType = vk::DescriptorType::eUniformBuffer;
        write.setBufferInfo(camera_info);
        device_.handle().updateDescriptorSets(write, nullptr);

        writeBoneDescriptor(i);

        // Lluvia: mapa desde arriba + parametros.
        vk::DescriptorImageInfo rain_info{};
        rain_info.sampler = *rain_sampler_;
        rain_info.imageView = *rain_map_.view();
        rain_info.imageLayout = compat::depthReadOnlyLayout();
        vk::WriteDescriptorSet rain_write{};
        rain_write.dstSet = *skin_sets_[i];
        rain_write.dstBinding = 2;
        rain_write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        rain_write.setImageInfo(rain_info);
        device_.handle().updateDescriptorSets(rain_write, nullptr);

        vk::DescriptorBufferInfo weather_info{};
        weather_info.buffer = *weather_buffers_[i].handle();
        weather_info.range = sizeof(GpuWeather);
        vk::WriteDescriptorSet weather_write{};
        weather_write.dstSet = *skin_sets_[i];
        weather_write.dstBinding = 3;
        weather_write.descriptorType = vk::DescriptorType::eUniformBuffer;
        weather_write.setBufferInfo(weather_info);
        device_.handle().updateDescriptorSets(weather_write, nullptr);

        // Propiedades de los shaders de superficie del usuario.
        vk::DescriptorBufferInfo surface_info{};
        surface_info.buffer = *surface_param_buffers_[i].handle();
        surface_info.range = VK_WHOLE_SIZE;
        vk::WriteDescriptorSet surface_write{};
        surface_write.dstSet = *skin_sets_[i];
        surface_write.dstBinding = 5;
        surface_write.descriptorType = vk::DescriptorType::eStorageBuffer;
        surface_write.setBufferInfo(surface_info);
        device_.handle().updateDescriptorSets(surface_write, nullptr);

        // Mapa de quemado de las zonas de fuego (siempre la misma imagen).
        vk::DescriptorImageInfo burn_info{};
        burn_info.sampler = *fire_pass_.mapSampler();
        burn_info.imageView = *fire_pass_.mapView();
        burn_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        vk::WriteDescriptorSet burn_write{};
        burn_write.dstSet = *skin_sets_[i];
        burn_write.dstBinding = 6;
        burn_write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        burn_write.setImageInfo(burn_info);
        device_.handle().updateDescriptorSets(burn_write, nullptr);

        // Lightmaps (VulkanRendererLightmaps.cpp): atlas y registros.
        writeLightmapDescriptors(i);
        writePsxFrameDescriptor(i);
    }
    writeDecalTextureDescriptors();
    createCloseDetail();

    // --- Post-proceso: SSAO (por frame), bloom (por nivel) y composicion ---
    constexpr std::uint32_t kBloomSets = kBloomLevels + (kBloomLevels - 1);
    // Texturas: SSAO (2 por frame), bloom (1 por set), composicion (3), rayos
    // de luz (2) e histograma (1). Storage: histograma (1), promedio (2) y
    // composicion (1).
    // Y la GI, el SSR y su filtro espacial: camara + 3 texturas por frame
    // cada uno (el filtro del SSR y el TAA, otra vez para el ojo derecho de VR),
    // + 1 textura por frame del SSR (su piramide de profundidad).
    const std::array<vk::DescriptorPoolSize, 3> post_sizes = {
    // Y las nubes: camara + 2 texturas por frame. Y el filtro de la GI:
    // camara + 3 texturas por frame.
        // (+ la luz volumetrica: 4 buffers y 4 texturas por frame.)
        // (+ la composicion por frame: 3 texturas, su exposicion y sus ajustes.)
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, kMaxFramesInFlight * 13},
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler,
                               // (+ kMaxFramesInFlight: la distorsion de la composicion)
                               // (+ 1: la mascara reactiva de FSR 3)
                               // (+ kMaxFramesInFlight: la profundidad de la composicion)
                               // (+ kMaxFramesInFlight: la LUT 3D de la composicion)
                               // (+ 2: el mapa de lo mas cercano de la profundidad de campo)
                               kMaxFramesInFlight * 32 + kBloomSets + 2 + 1 + 1 + 6 + 3 + 4 + 1 + 2},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, 3 + kMaxFramesInFlight * 2}};

    vk::DescriptorPoolCreateInfo post_pool_info{};
    post_pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
    post_pool_info.maxSets = kMaxFramesInFlight * 9 + kBloomSets + 5 + 3 + 1 + 1 + 1 + 1;
    post_pool_info.setPoolSizes(post_sizes);
    post_pool_ = vk::raii::DescriptorPool(device_.handle(), post_pool_info);

    const auto allocate = [&](const auto& pass, std::uint32_t count) {
        const std::vector<vk::DescriptorSetLayout> layouts(count, *pass.descriptorSetLayout());
        vk::DescriptorSetAllocateInfo alloc{};
        alloc.descriptorPool = *post_pool_;
        alloc.setSetLayouts(layouts);
        return vk::raii::DescriptorSets(device_.handle(), alloc);
    };
    ssao_sets_ = allocate(ssao_pass_, kMaxFramesInFlight);
    bloom_down_sets_ = allocate(bloom_down_pass_, kBloomLevels);
    bloom_up_sets_ = allocate(bloom_up_pass_, kBloomLevels - 1);
    composite_sets_ = allocate(composite_pass_, kMaxFramesInFlight);
    light_shaft_sets_ = allocate(light_shaft_pass_, 1);
    camera_fx_sets_ = allocate(camera_fx_pass_, 1);
    dof_tiles_sets_ = allocate(dof_tiles_pass_, 1);
    taa_sets_ = allocate(taa_pass_, 2);  // uno por ojo (VR)
    upscaler_motion_sets_ = allocate(upscaler_motion_pass_, 1);
    upscaler_reactive_sets_ = allocate(upscaler_reactive_pass_, 1);
    easu_sets_ = allocate(easu_pass_, 1);
    rcas_sets_ = allocate(rcas_pass_, 1);
    {
        // Cadena corta de FSR 1: composicion por frame (3 texturas, exposicion
        // y ajustes), EASU y RCAS (una textura cada uno).
        const std::array<vk::DescriptorPoolSize, 3> sizes = {
            vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, kMaxFramesInFlight},
            // (5 texturas por composicion: + la distorsion y la profundidad)
            // (+1: el histograma de la auto-exposicion sobre la imagen interna)
            // (+1 por composicion: la LUT 3D)
            vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, kMaxFramesInFlight * 6 + 3},
            vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, kMaxFramesInFlight + 1}};
        vk::DescriptorPoolCreateInfo info{};
        info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        info.maxSets = kMaxFramesInFlight + 3;
        info.setPoolSizes(sizes);
        early_pool_ = vk::raii::DescriptorPool(device_.handle(), info);
        const auto allocate_early = [&](const vk::raii::DescriptorSetLayout& layout, std::uint32_t count) {
            const std::vector<vk::DescriptorSetLayout> layouts(count, *layout);
            vk::DescriptorSetAllocateInfo alloc{};
            alloc.descriptorPool = *early_pool_;
            alloc.setSetLayouts(layouts);
            return vk::raii::DescriptorSets(device_.handle(), alloc);
        };
        early_composite_sets_ = allocate_early(composite_pass_.descriptorSetLayout(), kMaxFramesInFlight);
        early_easu_sets_ = allocate_early(easu_ldr_pass_.descriptorSetLayout(), 1);
        early_rcas_sets_ = allocate_early(rcas_ldr_pass_.descriptorSetLayout(), 1);
        early_histogram_sets_ = allocate_early(histogram_pass_.descriptorSetLayout(), 1);
    }
    outline_sets_ = allocate(outline_pass_, 1);
    game_outline_sets_ = allocate(game_outline_pass_, 1);
    ssgi_sets_ = allocate(ssgi_pass_, kMaxFramesInFlight);
    ssr_sets_ = allocate(ssr_pass_, kMaxFramesInFlight);
    ssr_resolve_sets_ = allocate(ssr_resolve_pass_, kMaxFramesInFlight * 2);  // por frame y ojo

    // --- Filtro de la GI ---
    {
        // Por frame: la vista y el ojo derecho de VR (temporal); la vista, las
        // caras de la sonda y el ojo derecho (cadenas del filtro espacial).
        constexpr std::uint32_t kTemporalSets = kMaxFramesInFlight * 2;
        constexpr std::uint32_t kAtrousSets = kMaxFramesInFlight * 3 * kGiAtrousIterations;
        constexpr std::uint32_t kGuideSets = kMaxFramesInFlight;
        const std::array<vk::DescriptorPoolSize, 3> sizes = {
            vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, kTemporalSets + kGuideSets},
            vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler,
                                   kTemporalSets * 4 + kAtrousSets * 3 + kGuideSets * 2},
            vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage,
                                   kTemporalSets * 3 + kAtrousSets * 2 + kGuideSets}};
        vk::DescriptorPoolCreateInfo info{};
        info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        info.maxSets = kTemporalSets + kAtrousSets + kGuideSets;
        info.setPoolSizes(sizes);
        gi_filter_pool_ = vk::raii::DescriptorPool(device_.handle(), info);

        const auto allocate_gi = [&](const ComputePass& pass, std::uint32_t count) {
            const std::vector<vk::DescriptorSetLayout> layouts(count, *pass.descriptorSetLayout());
            vk::DescriptorSetAllocateInfo alloc{};
            alloc.descriptorPool = *gi_filter_pool_;
            alloc.setSetLayouts(layouts);
            return vk::raii::DescriptorSets(device_.handle(), alloc);
        };
        gi_temporal_sets_ = allocate_gi(gi_temporal_pass_, kTemporalSets);
        gi_atrous_sets_ = allocate_gi(gi_atrous_pass_, kAtrousSets);
        gi_guide_sets_ = allocate_gi(gi_guide_pass_, kGuideSets);
    }

    // --- Filtros de las sombras y los reflejos por rayos ---
    // Temporales: por frame y ojo de VR. A trous de los reflejos: por frame y
    // pasada (la historia ya quedo en la temporal: no hay variantes por ojo).
    if (device_.rayTracingSupported()) {
        constexpr std::uint32_t kTemporalSets = kMaxFramesInFlight * 2;
        constexpr std::uint32_t kAtrousSets = kMaxFramesInFlight * kReflectionAtrousIterations;
        // Sombras (temporal y espacial) y reflejos (temporal): por frame y ojo.
        constexpr std::uint32_t kSets = kTemporalSets * 3 + kAtrousSets;
        const std::array<vk::DescriptorPoolSize, 3> sizes = {
            vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, kSets},
            vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, kSets * 7},
            vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage, kSets * 3}};
        vk::DescriptorPoolCreateInfo info{};
        info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        info.maxSets = kSets;
        info.setPoolSizes(sizes);
        rt_filter_pool_ = vk::raii::DescriptorPool(device_.handle(), info);
        const auto allocate_rt = [&](const ComputePass& pass, std::uint32_t count) {
            const std::vector<vk::DescriptorSetLayout> layouts(count, *pass.descriptorSetLayout());
            vk::DescriptorSetAllocateInfo alloc{};
            alloc.descriptorPool = *rt_filter_pool_;
            alloc.setSetLayouts(layouts);
            return vk::raii::DescriptorSets(device_.handle(), alloc);
        };
        rt_shadow_temporal_sets_ = allocate_rt(rt_shadow_temporal_pass_, kTemporalSets);
        rt_shadow_spatial_sets_ = allocate_rt(rt_shadow_spatial_pass_, kTemporalSets);
        rt_reflection_temporal_sets_ = allocate_rt(rt_reflection_temporal_pass_, kTemporalSets);
        rt_reflection_atrous_sets_ = allocate_rt(rt_reflection_atrous_pass_, kAtrousSets);

        // Guias de Ray Reconstruction: una por frame.
        const std::array<vk::DescriptorPoolSize, 3> guides_sizes = {
            vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, kMaxFramesInFlight},
            vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, kMaxFramesInFlight * 5},
            vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage, kMaxFramesInFlight * 3}};
        vk::DescriptorPoolCreateInfo guides_info{};
        guides_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        guides_info.maxSets = kMaxFramesInFlight;
        guides_info.setPoolSizes(guides_sizes);
        rr_guides_pool_ = vk::raii::DescriptorPool(device_.handle(), guides_info);
        const std::vector<vk::DescriptorSetLayout> guides_layouts(kMaxFramesInFlight, *rr_guides_pass_.descriptorSetLayout());
        vk::DescriptorSetAllocateInfo guides_alloc{};
        guides_alloc.descriptorPool = *rr_guides_pool_;
        guides_alloc.setSetLayouts(guides_layouts);
        rr_guides_sets_ = vk::raii::DescriptorSets(device_.handle(), guides_alloc);
    }
    histogram_sets_ = allocate(histogram_pass_, 1);
    exposure_average_sets_ = allocate(exposure_average_pass_, 1);

    // --- Vidrio: camara, luces, cascadas + seis texturas, por frame ---
    {
        const std::array<vk::DescriptorPoolSize, 3> glass_sizes = {
            vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, kMaxFramesInFlight * 3},
            // (+ el array de cubos de las sondas colocadas, binding 12.)
            // (Y el reflejo por rayos con su profundidad, 13 y 14.)
            vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler,
                                   kMaxFramesInFlight * 10},
            // + las luces por clusteres (10 y 11).
            vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, kMaxFramesInFlight * 2}};
        vk::DescriptorPoolCreateInfo glass_pool_info{};
        glass_pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
        glass_pool_info.maxSets = kMaxFramesInFlight;
        glass_pool_info.setPoolSizes(glass_sizes);
        glass_pool_ = vk::raii::DescriptorPool(device_.handle(), glass_pool_info);

        const std::vector<vk::DescriptorSetLayout> glass_layouts(
            kMaxFramesInFlight, *skinned_pass_.glassSetLayout());
        vk::DescriptorSetAllocateInfo glass_alloc{};
        glass_alloc.descriptorPool = *glass_pool_;
        glass_alloc.setSetLayouts(glass_layouts);
        glass_sets_ = vk::raii::DescriptorSets(device_.handle(), glass_alloc);
    }

    updateLightingDescriptors();
    updatePostDescriptors();
}

void VulkanRenderer::writeBoneDescriptor(std::uint32_t frame_index) {
    // Todo el buffer: el shader lo ve como un array de longitud variable.
    vk::DescriptorBufferInfo bones_info{};
    bones_info.buffer = *bone_buffers_[frame_index].handle();
    bones_info.range = VK_WHOLE_SIZE;

    vk::WriteDescriptorSet write{};
    write.dstSet = *skin_sets_[frame_index];
    write.dstBinding = 1;
    write.descriptorType = vk::DescriptorType::eStorageBuffer;
    write.setBufferInfo(bones_info);
    device_.handle().updateDescriptorSets(write, nullptr);
}

bool VulkanRenderer::ensureBoneCapacity(std::uint32_t frame_index, std::size_t bone_count) {
    const std::size_t capacity = bone_buffers_[frame_index].size() / sizeof(core::Mat4);
    if (bone_count <= capacity) {
        return false;
    }

    // Se dobla (como un std::vector) para no recrearlo cada vez que aparece un
    // actor mas. Es seguro: la fence de este frame garantiza que la GPU ya no
    // usa ni este buffer ni el descriptor set que apunta a el.
    const std::size_t new_capacity = std::max(bone_count, capacity * 2);
    bone_buffers_[frame_index].create(
        device_, sizeof(core::Mat4) * new_capacity, vk::BufferUsageFlagBits::eStorageBuffer,
        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    writeBoneDescriptor(frame_index);

    std::cout << "[Vulkan] Buffer de huesos del frame " << frame_index << " ampliado a "
              << new_capacity << " matrices\n";
    return true;
}

void VulkanRenderer::destroyActorListScratch(ActorListScratch* scratch) { delete scratch; }

VulkanRenderer::ActorListScratch& VulkanRenderer::actorListScratch() {
    if (!actor_list_) actor_list_.reset(new ActorListScratch());
    return *actor_list_;
}

void VulkanRenderer::updateActors(const scene::Scene& scene, std::uint32_t frame_index) {
    // Lo del frame anterior, para saber que se movio: por identidad (ver
    // ActorMotion). Solo la vista principal lleva el registro; las otras
    // (segunda vista del editor, Render Textures) ven lo mismo desde otra
    // camara y su frame no es "el anterior" de la principal. Mientras, las
    // cajas de la principal se apartan (se reutilizan en su frame siguiente).
    const bool main_view = actor_motion_view_;
    // v42: la vista principal conserva su lista entre frames y solo rehace lo
    // que cambia (VulkanRendererActors.cpp); las demas, aqui, entera.
    const bool persistent = enterActorLists(scene, main_view);
    if (persistent) {
        // (Nada que apartar: cada objeto conserva lo suyo.)
    } else if (main_view) {
        if (actor_boxes_stashed_) {
            submesh_bounds_.swap(stashed_submesh_bounds_);
            lod_bounds_.swap(stashed_lod_bounds_);
            actor_boxes_stashed_ = false;
        }
        previous_submesh_bounds_.swap(submesh_bounds_);
        previous_lod_bounds_.swap(lod_bounds_);
        previous_actor_motion_.swap(actor_motion_);
        actor_motion_.clear();
        previous_motion_matched_.assign(previous_actor_motion_.size(), 0);
        if (previous_motion_lookup_ready_) {
            previous_motion_lookup_.clear();
            previous_motion_lookup_ready_ = false;
        }
    } else if (!actor_boxes_stashed_ && !(persistent_actors_ && persistentActorStats().draws > 0)) {
        submesh_bounds_.swap(stashed_submesh_bounds_);
        lod_bounds_.swap(stashed_lod_bounds_);
        actor_boxes_stashed_ = true;
    }
    updateVirtualModels(scene);
    std::uint32_t motion_cursor = 0;
    std::size_t set_changes = 0;  // actores que entraron o salieron
    moved_spheres_.clear();
    moved_sphere_animated_.clear();
    entering_few_ = false;  // (la lista conservada lo sabe antes de hacerlos)
    actor_grid_ready_ = false;
    ++actor_list_serial_;
    updateGlassModels();

    beginMorph(main_view);  // formas de mezcla (VulkanRendererMorph.cpp)
    if (!persistent) {
        actor_draws_.clear();
        bone_staging_.clear();
        submesh_bounds_.clear();
        lod_bounds_.clear();
        gpu_clusters_.clear();
    }
    lod_triangles_ = 0;
    lod_actors_ = 0;
    culled_small_ = 0;
    culled_far_ = 0;  // NOCHE-PERF

    // Para los LODs: pixeles de pantalla por unidad del mundo a distancia 1
    // (la proyeccion de Vulkan lleva la Y invertida en m[1][1]).
    // En VR, la cabeza (la misma para los dos ojos: no cambian de LOD por
    // separado); la camara de la escena puede ser la del editor, lejos.
    const scene::Camera& lod_camera = xr_view_frame_ && shadow_camera_override_ != nullptr ? *shadow_camera_override_
                                      : xr_view_frame_ && camera_override_ != nullptr     ? *camera_override_
                                                                                          : scene.camera();
    const core::Vec3 camera_position = lod_camera.position();
    virtual_lod_camera_ = camera_position;
    // Con la resolucion interna: si el presupuesto la baja, los LODs tambien
    // pueden ser mas simples (hay menos pixeles que llenar).
    const float pixels_per_unit = std::abs(lod_camera.projection().m[1][1]) * 0.5f *
                                  static_cast<float>(std::max(render_extent_.height, 1u));
    // Para los mips de las texturas, a la resolucion de salida (texelNeed).
    const float texel_pixels_per_meter = texelPixelsPerMeter(lod_camera);
    // Lo que chooseLod() deja desviarse la malla, en metros por metro de
    // distancia (sin LODs, nada). Con geometria virtualizada, lo que deje ella si
    // es mas.
    const float mesh_error = virtual_models_.empty() ? std::max(post_.lod_pixel_error, 0.05f)
                                                     : std::max(post_.lod_pixel_error, std::max(virtualPixelError(), 0.05f));
    lod_error_per_meter_ = post_.lods && pixels_per_unit > 0.0f ? mesh_error / pixels_per_unit : 0.0f;
    // --- Fundido de LOD: reloj y limpieza (solo la vista principal) ---
    // Sin culling en la GPU (modo compatible) no hay lotes donde dibujar el
    // nivel que sale: salto seco.
    // En el PSX, tampoco: su nivel recortado no tiene de donde venir.
    const bool lod_fades = main_view && post_.lods && lodFadeEnabled() && !device_.compatMode() && !psxNow();
    if (main_view) {
        const auto now = std::chrono::steady_clock::now();
        const float dt = lod_fade_frame_ == 0 ? 0.0f : std::chrono::duration<float>(now - lod_fade_clock_).count();
        lod_fade_dt_ = std::clamp(dt, 0.0f, 0.1f);
        lod_fade_clock_ = now;
        ++lod_fade_frame_;
        actor_clock_ += std::clamp(static_cast<double>(dt), 0.0, 1.0);
        // Los de actores que ya no estan (o ya no se ven) desde el frame anterior.
        for (auto it = lod_fades_.begin(); it != lod_fades_.end();) {
            it = it->second.frame + 1 < lod_fade_frame_ || !lod_fades ? lod_fades_.erase(it) : std::next(it);
        }
    }
    // Error del LOD de los personajes en la vista (kAnimatedLodPixels, o el
    // del usuario si es menor), con el mismo escalado que post_ ya lleva
    // encima del del usuario: gama (F2-8, lodScaleFor), palanca Lod del
    // presupuesto y perfil movil. Un min() directo con post_ lo anulaba.
    const float lod_bias = std::max(post_.lod_pixel_error, 0.05f) / std::max(user_post_.lod_pixel_error, 0.05f);
    // Pixeles de los que se ven: con DLSS Rendimiento, medio pixel de la imagen
    // interna es uno entero en pantalla (la cara y las manos cambiaban de malla
    // al doble de cerca).
    const float shown_scale =
        render_texture_target_ < 0
            ? std::min(static_cast<float>(render_extent_.height) / static_cast<float>(std::max(outputExtent().height, 1u)), 1.0f)
            : 1.0f;
    const float animated_lod_pixels = std::min(user_post_.lod_pixel_error, kAnimatedLodPixels) * lod_bias * shown_scale;
    // Objetos diminutos: el umbral de la gama (1.5 px en Bajo .. 0.5 en Ultra)
    // o el del presupuesto si es mayor. En VR y en el movil, el de siempre.
    // Movil en Baja: 2 px (piezas pequenas de los personajes lejanos, adornos).
    const float tiny_base = mobile_level_ == 0                     ? 2.0f
                            : xr_view_frame_ || mobile_level_ >= 0 ? 0.5f
                                                                   : tinyObjectPixelsFor(hardware_.tier);
    // MALLAS-DETALLE: con menos detalle de actores, el umbral sube (3 px en Bajo, 1.5 en Medio).
    const float detail_pixels = actor_detail_ == 0 ? 3.0f : actor_detail_ == 1 ? 1.5f : 0.0f;
    const float cull_pixels = std::max(tiny_base, std::max(budget_.cullPixels(), detail_pixels));
    culled_detail_shadows_ = 0;
    // Con histeresis solo en la vista principal (otra camara ve otros
    // tamanos): se oculta por debajo del umbral y vuelve por encima de 1.25
    // veces, asi no parpadea en el borde. Lo de cada actor el frame anterior
    // va por su identidad (ActorMotion::tiny): un actor que entra o sale no
    // cambia el de los demas (antes, por indice, se perdia el de todos).
    if (!persistent) {
        draw_batches_.clear();
        batch_first_.assign(skinned_models_.size(), UINT32_MAX);
        batch_of_group_.clear();
    }
    // NOCHE-PERF: corte por distancia de los actores, solo con el perfil movil.
    const float far_cut = mobile_level_ >= 0 ? mobile_actor_distance_ : 0.0f;
    const float far_cut2 = far_cut * far_cut;
    // --- Capas de render y viewmodel (RM-capas) ---
    // La camara de esta vista (la de la Render Texture, la del ojo...): su
    // culling mask y su arma en primera persona. En VR no hay viewmodel (el
    // campo de vision es el del casco). El sol: sus capas con sombra.
    const scene::Camera& view_camera = camera_override_ != nullptr ? *camera_override_ : scene.camera();
    const std::uint32_t culling_mask = view_camera.cullingMask();
    const scene::Camera::Viewmodel& viewmodel = view_camera.viewmodel();
    // VR (RM2-capas, CameraViewmodel::in_vr): sin tocar la geometria (matriz
    // identidad: la misma en los dos ojos), solo la profundidad comprimida.
    const bool xr_view = xr_view_frame_ || xr_eye_target_ >= 0;
    const bool viewmodel_on = viewmodel.active() && !view_camera.orthographic() && (!xr_view || viewmodel.in_vr);
    const core::Mat4 viewmodel_matrix =
        viewmodel_on && !xr_view ? scene::viewmodelMatrix(view_camera) : core::Mat4::identity();
    const float viewmodel_radius_scale =
        viewmodel_on && !xr_view
            ? scene::viewmodelDepthScale(view_camera.nearPlane(), viewmodel.near_plane) *
                  std::max(1.0f, scene::viewmodelFovScale(view_camera.fovY(), viewmodel.fov_y))
            : 1.0f;
    viewmodel_depth_range_ = scene::viewmodelDepthRange(viewmodel);
    viewmodel_draws_ = 0;
    viewmodel_shadow_draws_.clear();
    const bool viewmodel_shadows = viewmodel_on && viewmodel.casts_shadows;
    sun_shadow_layers_ = scene.lights().sun.shadow_layers;
    // La culling mask de esta vista (RM2-capas): la usan tambien las
    // particulas, el VFX, los terrenos, los bloques, la vegetacion, el agua,
    // los sprites y los decals.
    view_layers_ = culling_mask;
    actor_view_layers_ = culling_mask;
    layer_override_ = false;

    // v31-hilos: la caja de cada lote crece con la de sus clusteres
    // (drawGpuClusters no graba los que caen enteros fuera de la vista).
    const auto grow_batch_bounds = [](DrawBatch& batch, const GpuCluster& cluster) {
        const Vec3 low{cluster.bounds_min.x, cluster.bounds_min.y, cluster.bounds_min.z};
        const Vec3 high{cluster.bounds_max.x, cluster.bounds_max.y, cluster.bounds_max.z};
        if (!batch.bounded) {
            batch.bounds = core::Aabb{low, high};
            batch.bounded = true;
            return;
        }
        batch.bounds.min = Vec3{std::min(batch.bounds.min.x, low.x), std::min(batch.bounds.min.y, low.y),
                                std::min(batch.bounds.min.z, low.z)};
        batch.bounds.max = Vec3{std::max(batch.bounds.max.x, high.x), std::max(batch.bounds.max.y, high.y),
                                std::max(batch.bounds.max.z, high.z)};
    };
    std::optional<core::CpuZone> list_zone;
    list_zone.emplace("Lista de actores");
    // v31-hilos: la lista en tres pasos, con el mismo resultado que el bucle
    // de antes (actor a actor, en orden):
    //  1) En serie, lo que depende de los actores de antes: quien entra
    //     (modelo en la GPU, distancia), su registro del frame anterior
    //     (cursor y tabla), sus formas de mezcla y los pixeles de cada modelo.
    //  2) En paralelo, por tramos (build_chunk): el dibujo de cada uno
    //     (LOD, cajas, diminuto, fundido, registro de movimiento) en su hueco,
    //     y sus huesos, cajas y clusteres en las listas de su tramo.
    //  3) Los tramos, en orden, a las listas del frame: huesos y cajas en
    //     paralelo (con los indices corregidos) y los clusteres a sus lotes
    //     en serie (los lotes salen en el orden de siempre, el de la primera
    //     vez que aparece cada uno).
    using ActorListPrep = ActorListScratch::Prep;
    using ActorListFade = ActorListScratch::Fade;
    using ActorListCluster = ActorListScratch::Cluster;
    using ActorListChunk = ActorListScratch::Chunk;
    // --- Fundido de LOD de un actor (vista principal, con lod_fades) ---
    // Sigue el que lleva o empieza uno si su nivel cambio desde el frame
    // anterior (same_model: el mismo modelo y la misma clase de dibujo; otra
    // version del mismo modelo, p. ej. el streaming de texturas, tambien vale:
    // sus niveles son los mismos). El mapa no se toca aqui (otros tramos lo
    // leen): el cambio se apunta en `fades` y se aplica al juntar, en orden.
    const auto update_lod_fade = [&](ActorDraw& draw, std::uint64_t identity, const ActorMotion* before,
                                     bool same_model, std::uint32_t level_count,
                                     std::vector<ActorListFade>& fades) {
        const auto found = lod_fades_.find(identity);
        bool tracked = found != lod_fades_.end();
        LodFade f = tracked ? found->second : LodFade{};
        if (before != nullptr && same_model && before->lod != draw.lod && before->lod <= level_count) {
            if (tracked && f.to == before->lod && f.from == draw.lod) {
                // Vuelve al nivel que salia antes de acabar: el mismo fundido
                // al reves, sin salto (lo que se veia de cada nivel sigue) y con
                // la trama invertida (cada nivel conserva sus pixeles).
                f = LodFade{before->lod, draw.lod, 1.0f - std::clamp(f.progress, 0.0f, 1.0f), 0, !f.flip};
            } else if (tracked && f.to == before->lod && f.progress < 0.5f && f.from <= level_count) {
                // Otro cambio a menos de la mitad del fundido: sale el nivel que
                // mas se veia (el de antes del fundido).
                f = LodFade{f.from, draw.lod, 0.0f, 0, false};
            } else {
                f = LodFade{before->lod, draw.lod, 0.0f, 0, false};
            }
            tracked = true;
        }
        if (!tracked) return;
        f.progress += lod_fade_dt_ / kLodFadeSeconds;
        f.frame = lod_fade_frame_;
        if (f.to != draw.lod || f.progress >= 1.0f || f.from > level_count || f.from == f.to) {
            fades.push_back(ActorListFade{identity, true, f});
            return;
        }
        fades.push_back(ActorListFade{identity, false, f});
        draw.lod_fade_from = f.from;
        draw.lod_fade = std::max(f.progress, 0.0f);
        draw.lod_fade_flip = f.flip;
    };
    // Geometria virtualizada: donde se dibuja con mallas. En lo demas (Wireframe...), los
    // LODs de siempre, tambien en las sombras.
    const bool virtual_views = meshGeometryAllowed();
    // Lo que se dibuja de un actor: solo lee lo comun (los modelos, la vista, el
    // frame anterior) y escribe en su dibujo, su registro y las listas de su tramo.
    // Lo usan los dos caminos: la lista entera (abajo) y la conservada.
    const auto build_actor = [&](ActorListChunk& out, const ActorListPrep& prep, ActorDraw& draw, ActorMotion* motion,
                                 const ActorMotion* before, const std::vector<core::Aabb>& boxes_before,
                                 const std::vector<core::Aabb>& lod_boxes_before, std::uint32_t k) {
        const scene::Actor& actor = scene.actors()[prep.actor];
        const std::uint32_t actor_index = prep.actor;
        const std::uint64_t identity = prep.identity;
        const std::vector<core::Mat4>& bones = actor.animator.boneMatrices();
        draw = ActorDraw{};
        draw.scene_actor = actor_index;
        draw.id = identity;
        draw.model = actor.model;
        // Capas (RM-capas): fuera de la culling mask, la camara no lo ve (su
        // sombra si, como "solo sombras"). En las capas del viewmodel, con el
        // campo de vision de la viewmodel y sin sombra propia.
        draw.layers = actor.layers;
        const bool layer_visible = scene::layersVisible(actor.layers, culling_mask);
        draw.viewmodel = viewmodel_on && layer_visible && !actor.shadows_only &&
                         scene::layersVisible(actor.layers, viewmodel.layers);
        const core::Mat4 actor_transform = draw.viewmodel ? viewmodel_matrix * actor.transform : actor.transform;
        draw.transform = actor_transform;
        draw.bone_offset = static_cast<std::uint32_t>(out.bones.size());  // del tramo (se corrige al juntar)
        draw.bounds_center = actor.bounds_center;
        draw.bounds_radius = actor.bounds_radius;
        if (draw.viewmodel) {
            const core::Vec4 c = viewmodel_matrix * core::Vec4{actor.bounds_center.x, actor.bounds_center.y,
                                                               actor.bounds_center.z, 1.0f};
            draw.bounds_center = Vec3{c.x, c.y, c.z};
            draw.bounds_radius = actor.bounds_radius * viewmodel_radius_scale;
            ++out.viewmodel_draws;
        }
        draw.cast_shadows = actor.cast_shadows && !draw.viewmodel;
        draw.shadows_only = actor.shadows_only || !layer_visible;
        draw.actor_shadows_only = actor.shadows_only;
        draw.dissolve = actor.tint.w < 0.999f;
        draw.smooth_fade = draw.dissolve && actor.smooth_fade;
        draw.opacity = std::clamp(actor.tint.w, 0.0f, 1.0f);
        // Formas de mezcla con algun peso: sus vertices deformados (y nunca en
        // los lotes de lo rigido, que comparten los del modelo).
        draw.morph = prep.morph;  // (primer paso)
        if (draw.morph != UINT32_MAX) {
            // Lo que las formas con peso sacan de la malla base: la esfera
            // crece (con la escala mayor del objeto). Contar tambien las que
            // estan a 0 la hacia de decenas de metros en un modelo con muchas,
            // y se dibujaba en todas las cascadas.
            const core::Mat4& t = draw.transform;
            const float scale = std::max(core::length(Vec3{t.m[0][0], t.m[0][1], t.m[0][2]}), std::max(core::length(Vec3{t.m[1][0], t.m[1][1], t.m[1][2]}), core::length(Vec3{t.m[2][0], t.m[2][1], t.m[2][2]})));
            draw.bounds_radius += morph_instances_[draw.morph].reach * scale;
        }
        // Dibujando una Render Texture: lo que la muestra (la pantalla) no lo
        // ve su camara; si no, sale dentro de si misma una y otra vez (tunel).
        // Su sombra sigue.
        if (render_texture_target_ >= 0) {
            for (const SkinnedModel::RenderTextureRef& ref : skinned_models_[actor.model].renderTextureRefs()) {
                if (ref.texture == render_texture_target_) {
                    draw.shadows_only = true;
                    break;
                }
            }
        }

        // Con un solo hueso todo el modelo se mueve con el: la caja de cada
        // submalla en el mundo es la de reposo por (actor x hueso).
        const SkinnedModel& model = skinned_models_[actor.model];
        const std::uint32_t model_revision = modelRevision(actor.model);
        core::Mat4 rigid_to_world = core::Mat4::identity();
        if (model.rigid() && bones.size() == 1 && draw.morph == UINT32_MAX) {
            draw.per_submesh = true;
            const core::Mat4 to_world = actor_transform * bones[0];
            rigid_to_world = to_world;
            // Quieto desde el frame anterior (mismo modelo, misma version y
            // misma matriz): sus cajas son las mismas y se copian.
            const bool same_place = before != nullptr && before->per_submesh && before->model == actor.model &&
                                    before->model_revision == model_revision &&
                                    std::memcmp(&before->to_world, &to_world, sizeof(core::Mat4)) == 0;
            bool first_box = true;
            const auto grow_world_box = [&](const core::Aabb& box) {
                if (first_box) {
                    draw.world_box = box;
                    first_box = false;
                } else {
                    draw.world_box.min = Vec3{std::min(draw.world_box.min.x, box.min.x), std::min(draw.world_box.min.y, box.min.y),
                                              std::min(draw.world_box.min.z, box.min.z)};
                    draw.world_box.max = Vec3{std::max(draw.world_box.max.x, box.max.x), std::max(draw.world_box.max.y, box.max.y),
                                              std::max(draw.world_box.max.z, box.max.z)};
                }
            };

            draw.max_scale = same_place
                                 ? before->max_scale
                                 : std::max(core::length(Vec3{to_world.m[0][0], to_world.m[0][1], to_world.m[0][2]}), std::max(core::length(Vec3{to_world.m[1][0], to_world.m[1][1], to_world.m[1][2]}), core::length(Vec3{to_world.m[2][0], to_world.m[2][1], to_world.m[2][2]})));
            // LOD de la camara (las cascadas eligen el suyo por texel), con
            // histeresis desde el del frame anterior (vista principal).
            const bool same_model = before != nullptr && before->per_submesh && before->model == actor.model;
            if (!model.lods().empty()) {
                draw.shape = BoxShape::of(core::transformAabb(to_world, model.box()), draw.bounds_center, draw.bounds_radius);
            }
            draw.lod = chooseLod(model, to_world, draw.bounds_center, draw.bounds_radius, camera_position,
                                 pixels_per_unit, 0.0f, main_view && same_model ? before->lod : UINT32_MAX, draw.shape);
            // --- Geometria virtualizada (VulkanRendererVirtual.cpp) ---
            // Sus materiales opacos no van a los lotes de clusteres: cada trozo
            // elige su detalle en la GPU. Disolviendose, por el camino de siempre
            // (recorta), y tambien los demas materiales del modelo.
            draw.virtual_shadow = virtual_views && virtualModel(actor.model) && !draw.dissolve && !draw.viewmodel;
            draw.virtual_drawn = draw.virtual_shadow && !draw.shadows_only;  // (y no diminuto, abajo)
            const bool all_virtual = draw.virtual_drawn && virtual_models_[actor.model].all;
            // --- Fundido de LOD: el nivel cambio desde el frame anterior ---
            if (lod_fades && !draw.shadows_only && !all_virtual) {
                update_lod_fade(draw, identity, before, same_model, static_cast<std::uint32_t>(model.lods().size()),
                                out.fades);
            }
            // Cajas en el mundo de las submallas que se dibujan: las de LOD0
            // solo con LOD0 (con otro LOD no hacian falta y eran la mitad del
            // trabajo con objetos lejanos); quien las pida usa world_box.
            if (draw.lod == 0) {
                const std::vector<asset::SubMesh>& submeshes = model.submeshes();
                draw.lod0_bounds = true;
                draw.first_bounds = static_cast<std::uint32_t>(out.submesh_bounds.size());
                if (same_place && before->lod0_bounds &&
                    before->first_bounds + submeshes.size() <= boxes_before.size()) {
                    for (std::size_t i = 0; i < submeshes.size(); ++i) {
                        out.submesh_bounds.push_back(boxes_before[before->first_bounds + i]);
                        grow_world_box(out.submesh_bounds.back());
                    }
                } else {
                    for (const asset::SubMesh& submesh : submeshes) {
                        out.submesh_bounds.push_back(core::transformAabb(
                            to_world, core::Aabb{submesh.bounds_min, submesh.bounds_max}));
                        grow_world_box(out.submesh_bounds.back());
                    }
                }
            }
            // Mas pequeno que un pixel (o lo que diga el presupuesto): la
            // camara no lo dibuja; su sombra sigue.
            const float camera_distance = core::length(draw.bounds_center - camera_position);
            const bool far_enough = camera_distance > draw.bounds_radius;
            const float screen_pixels = far_enough ? draw.bounds_radius * pixels_per_unit / camera_distance : 0.0f;
            bool tiny = false;
            if (tiny_hysteresis_view_) {
                const bool was_tiny = before != nullptr && before->tiny;
                tiny = far_enough && tinyObject(screen_pixels, cull_pixels, was_tiny);
            } else {
                tiny = far_enough && screen_pixels < cull_pixels;
            }
            if (tiny) ++out.culled_small;
            draw.tiny = tiny;
            draw.virtual_drawn = draw.virtual_drawn && !tiny;
            const auto is_virtual = [&](const asset::SubMesh& submesh) {
                return draw.virtual_drawn && virtualMaterialOf(actor.model, submesh.material);
            };
            // MALLAS-DETALLE: en Bajo la pieza diminuta tampoco da sombra (en el mapa de sombras del movil es
            // menos de un texel y era un draw mas por pieza de cada personaje lejano).
            if (tiny && actor_detail_ == 0 && draw.cast_shadows && !draw.shadows_only) {
                draw.cast_shadows = false;
                ++out.culled_detail_shadows;
            }
            const std::vector<asset::SubMesh>& lod_submeshes = model.lodSubmeshes(draw.lod);
            if (draw.lod > 0) {
                ++out.lod_actors;
                draw.first_lod_bounds = static_cast<std::uint32_t>(out.lod_bounds.size());
                if (same_place && before->lod == draw.lod &&
                    before->first_lod_bounds + lod_submeshes.size() <= lod_boxes_before.size()) {
                    for (std::size_t i = 0; i < lod_submeshes.size(); ++i) {
                        out.lod_bounds.push_back(lod_boxes_before[before->first_lod_bounds + i]);
                        grow_world_box(out.lod_bounds.back());
                    }
                } else {
                    for (const asset::SubMesh& submesh : lod_submeshes) {
                        out.lod_bounds.push_back(core::transformAabb(
                            to_world, core::Aabb{submesh.bounds_min, submesh.bounds_max}));
                        grow_world_box(out.lod_bounds.back());
                    }
                }
                // world_box sigue cubriendo LOD0 (las sombras, el vidrio y el
                // picking pueden dibujarlo sin sus cajas): la caja de todo el
                // modelo, con UNA transformacion (o la del frame anterior).
                if (!model.submeshes().empty()) {
                    if (same_place) {
                        grow_world_box(before->world_box);
                    } else {
                        core::Aabb whole{model.submeshes().front().bounds_min, model.submeshes().front().bounds_max};
                        for (const asset::SubMesh& submesh : model.submeshes()) {
                            whole.min = Vec3{std::min(whole.min.x, submesh.bounds_min.x),
                                             std::min(whole.min.y, submesh.bounds_min.y),
                                             std::min(whole.min.z, submesh.bounds_min.z)};
                            whole.max = Vec3{std::max(whole.max.x, submesh.bounds_max.x),
                                             std::max(whole.max.y, submesh.bounds_max.y),
                                             std::max(whole.max.z, submesh.bounds_max.z)};
                        }
                        grow_world_box(core::transformAabb(to_world, whole));
                    }
                }
            }
            for (const asset::SubMesh& submesh : lod_submeshes) {
                if (!is_virtual(submesh)) out.lod_triangles += submesh.index_count / 3;
            }

            // Sus clusteres los descarta la GPU: caja en el mundo y lote
            // (modelo x material, compartido con los demas actores). La
            // matriz de mundo va detras de sus huesos.
            const std::uint32_t instance = draw.bone_offset + static_cast<std::uint32_t>(bones.size());
            for (std::uint32_t i = 0; i < lod_submeshes.size(); ++i) {
                const std::uint32_t group = model.lodSubmeshGroup(draw.lod, i);
                if (group == SkinnedModel::kNoGroup || draw.shadows_only || tiny || draw.smooth_fade || draw.viewmodel) {
                    // Transparente, solo sombras o diminuto: la camara no lo ve
                    // (fundido suave: lo dibuja recordGlassPass mezclado).
                    continue;
                }
                const asset::SubMesh& submesh = lod_submeshes[i];
                if (is_virtual(submesh)) continue;
                const core::Aabb& box = draw.lod > 0 ? out.lod_bounds[draw.first_lod_bounds + i]
                                                     : out.submesh_bounds[draw.first_bounds + i];  // del LOD elegido
                GpuCluster cluster{};
                // El relieve teselado sube la superficie: la caja crece lo que
                // sube, para que el culling no la descarte asomando.
                const SkinnedModel::Material& cluster_material = model.materials()[model.drawGroups()[group].material];
                const float relief = tessellatedMaterial(cluster_material) ? cluster_material.emissive.w : 0.0f;
                const Vec3 grow{relief, relief, relief};
                cluster.bounds_min = toVec4(box.min - grow, 0.0f);
                cluster.bounds_max = toVec4(box.max + grow, 0.0f);
                cluster.first_index = submesh.first_index;
                cluster.index_count = submesh.index_count;
                // Su lote (modelo, grupo) se busca o se crea al juntar (en orden).
                ActorListCluster& item = out.clusters.emplace_back();
                item.kind = ActorListCluster::kDraw;
                item.model = actor.model;
                item.group = group;
                item.lod = draw.lod;
                item.submesh = i;
                item.closed = model.closed(draw.lod);
                item.tint_dissolve = actor.tint.w < 0.999f;
                // Por mesh shaders si el modelo tiene meshlets, es una malla
                // cerrada y el material usa el shader estandar (los del
                // usuario son vertex shaders). Solo cerradas: lo que ganan
                // los meshlets en la camara es descartar los que miran hacia
                // atras; en mallas abiertas (hierba, follaje) el culling de
                // clusters ya hace el resto y el task shader solo sumaba
                // (medido: 1.94 ms frente a 1.71 en la hierba de minecraft).
                // (Solo cuenta si este cluster crea el lote.)
                const SkinnedModel::Material& batch_material = model.materials()[model.drawGroups()[group].material];
                item.mesh_candidate = meshGeometryAllowed() && model.hasMeshlets() && model.closed(draw.lod) &&
                                      batch_material.surface_shader < 0 && model.maxClusterMeshlets() <= 256 &&
                                      !tessellatedMaterial(batch_material);
                cluster.instance = instance;  // del tramo (se corrige al juntar)
                item.cluster = cluster;
            }
            // --- Fundido de LOD: el nivel que sale, en los mismos lotes ---
            // Con el hueco siguiente al de la instancia (lod_fade_slot, su
            // matriz se copia abajo): su registro lleva la trama inversa. Los
            // lotes que lo reciben (y los del que entra) van con la pipeline
            // con recorte, como la disolucion.
            if (draw.lod_fade < 1.0f && !draw.shadows_only && !tiny && !draw.smooth_fade && !draw.viewmodel) {
                const std::uint32_t from = draw.lod_fade_from;
                const std::vector<asset::SubMesh>& from_submeshes = model.lodSubmeshes(from);
                for (std::uint32_t i = 0; i < from_submeshes.size(); ++i) {
                    const std::uint32_t group = model.lodSubmeshGroup(from, i);
                    if (group == SkinnedModel::kNoGroup) continue;
                    const asset::SubMesh& submesh = from_submeshes[i];
                    if (is_virtual(submesh)) continue;
                    const core::Aabb box =
                        core::transformAabb(rigid_to_world, core::Aabb{submesh.bounds_min, submesh.bounds_max});
                    grow_world_box(box);
                    out.lod_triangles += submesh.index_count / 3;
                    GpuCluster cluster{};
                    const SkinnedModel::Material& cluster_material = model.materials()[model.drawGroups()[group].material];
                    const float relief = tessellatedMaterial(cluster_material) ? cluster_material.emissive.w : 0.0f;
                    const Vec3 grow{relief, relief, relief};
                    cluster.bounds_min = toVec4(box.min - grow, 0.0f);
                    cluster.bounds_max = toVec4(box.max + grow, 0.0f);
                    cluster.first_index = submesh.first_index;
                    cluster.index_count = submesh.index_count;
                    // Al juntar: si su lote va por mesh shaders, con los
                    // meshlets de este nivel (lod, submesh); si no existe, se
                    // crea sin meshlets.
                    cluster.instance = instance + 1;  // del tramo
                    ActorListCluster& item = out.clusters.emplace_back();
                    item.kind = ActorListCluster::kFadeOut;
                    item.model = actor.model;
                    item.group = group;
                    item.lod = from;
                    item.submesh = i;
                    item.closed = model.closed(from);
                    item.cluster = cluster;
                }
                // Los lotes del nivel que entra, tambien con recorte.
                const std::vector<asset::SubMesh>& to_submeshes = model.lodSubmeshes(draw.lod);
                // (Al juntar, y solo si su lote ya existe en ese punto.)
                for (std::uint32_t i = 0; i < to_submeshes.size(); ++i) {
                    const std::uint32_t group = model.lodSubmeshGroup(draw.lod, i);
                    if (group == SkinnedModel::kNoGroup || is_virtual(to_submeshes[i])) continue;
                    ActorListCluster& item = out.clusters.emplace_back();
                    item.kind = ActorListCluster::kFadeInMark;
                    item.model = actor.model;
                    item.group = group;
                }
            }
        } else if (bones.size() > 1) {
            // Animado con esqueleto: sus LODs comparten los vertices (y los
            // pesos de los huesos), solo cambian los triangulos. Se elige con
            // su esfera, como un rigido, pero con menos error en pantalla: un
            // personaje es lo que se mira (con 4 px a 10-15 m la cara, las
            // manos y las armas ya se deformaban): animated_lod_pixels, con
            // el escalado de la gama. Sus sombras del sol siguen con el error
            // de siempre (shadow_lod).
            // Con histeresis desde el nivel del frame anterior y fundido,
            // como los rigidos (drawCpuActors dibuja los dos niveles).
            const bool same_model = before != nullptr && !before->per_submesh && before->model == actor.model;
            draw.lod = chooseLod(model, actor_transform, draw.bounds_center, draw.bounds_radius, camera_position,
                                 pixels_per_unit, oldAnimatedLods() ? 0.0f : animated_lod_pixels,
                                 main_view && same_model ? before->lod : UINT32_MAX);
            draw.shadow_lod = chooseLod(model, actor_transform, draw.bounds_center, draw.bounds_radius,
                                        camera_position, pixels_per_unit);
            if (draw.lod > 0) ++out.lod_actors;
            if (lod_fades && !draw.shadows_only && !draw.viewmodel && !draw.smooth_fade) {
                update_lod_fade(draw, identity, before, same_model, static_cast<std::uint32_t>(model.lods().size()),
                                out.fades);
            }
        }


        // Movimiento: transform distinto del frame anterior, o animado con
        // esqueleto (se deforma cada frame). Un actor que entra solo marca su
        // esfera (si proyecta sombra).
        const bool animated = !draw.per_submesh;
        // Un rigido que se mueve seguido, aparte en las sombras del sol (v42).
        std::uint8_t moves = 0;
        std::int8_t parks = 0;
        double moved_at = -1e9;
        if (main_view && before == nullptr && moving_shadows_ && entering_few_ && !animated) {
            draw.mobile = true;
            parks = kJustAppeared;
            moved_at = actor_clock_;
        }
        if (main_view && before != nullptr && moving_shadows_) {
            constexpr double kGap = 0.5;            // s: entre dos pasos del mismo movimiento
            constexpr std::uint8_t kSteps = 3;      // colocarlo una vez no cuenta
            moves = before->moves;
            parks = before->parks;
            moved_at = before->moved_at;
            draw.mobile = before->mobile && !animated;
            if (std::memcmp(&before->transform, &draw.transform, sizeof(core::Mat4)) != 0) {
                moves = actor_clock_ - moved_at < kGap ? static_cast<std::uint8_t>(std::min(moves + 1, 250)) : std::uint8_t{1};
                moved_at = actor_clock_;
                draw.mobile = !animated && (draw.mobile || moves >= kSteps);
                if (moves >= kSteps) parks = std::max<std::int8_t>(parks, 0);
            } else if (draw.mobile && actor_clock_ - moved_at > movingRest(parks)) {
                draw.mobile = false;
                moves = 0;
                if (parks < 100) ++parks;
            }
        }
        if (main_view) {
            if (before != nullptr) {
                // (Las cascadas ya no se redibujan por turno si su encuadre no
                // cambia: lo que cambie aqui tiene que llegar como movimiento.)
                // (Un rigido con formas de mezcla pasa a animado y vuelve cuando
                // sus pesos vuelven a 0: before->animated != animated.)
                if (animated || before->animated != animated || before->mobile != draw.mobile ||
                    before->cast_shadows != draw.cast_shadows ||
                    before->model != draw.model || before->opacity != draw.opacity || before->layers != draw.layers ||
                    std::memcmp(&before->transform, &draw.transform, sizeof(core::Mat4)) != 0) {
                    out.moved_spheres.push_back(toVec4(before->center, before->radius));
                    out.moved_spheres.push_back(toVec4(draw.bounds_center, draw.bounds_radius));
                    // Los animados no van en la cache de las cascadas (se dibujan
                    // encima cada frame): moverlos no la invalida. Lo rigido que
                    // se mueve seguido, igual.
                    out.moved_animated.push_back(before->animated || before->mobile);
                    out.moved_animated.push_back(animated || draw.mobile);
                }
            } else {
                ++out.set_changes;
                if (draw.cast_shadows) {
                    out.moved_spheres.push_back(toVec4(draw.bounds_center, draw.bounds_radius));
                    out.moved_animated.push_back(animated || draw.mobile);
                }
            }
            ActorMotion& record = *motion;
            record = ActorMotion{};
            record.id = identity;
            record.transform = draw.transform;
            record.to_world = rigid_to_world;
            record.center = draw.bounds_center;
            record.radius = draw.bounds_radius;
            record.cast_shadows = draw.cast_shadows;
            record.opacity = draw.opacity;
            record.animated = animated;
            record.per_submesh = draw.per_submesh;
            record.lod0_bounds = draw.lod0_bounds;
            record.lod = draw.lod;
            record.model = draw.model;
            record.model_revision = model_revision;
            record.first_bounds = draw.first_bounds;
            record.first_lod_bounds = draw.first_lod_bounds;
            record.max_scale = draw.max_scale;
            record.world_box = draw.world_box;
            record.layers = draw.layers;  // (RM2-capas)
            record.tiny = draw.tiny;
            record.mobile = draw.mobile;
            record.moves = moves;
            record.parks = parks;
            record.moved_at = moved_at;
        }
        out.bones.insert(out.bones.end(), bones.begin(), bones.end());
        if (draw.per_submesh) {
            out.bones.push_back(rigid_to_world);  // la instancia (actor x hueso)
            // Fundido de LOD: el hueco del nivel que sale (instance + 1 en
            // sus clusteres), fuera de bone_entries: su matriz del frame
            // anterior se copia de la de la instancia (ver abajo).
            if (draw.lod_fade < 1.0f) {
                draw.lod_fade_slot = static_cast<std::uint32_t>(out.bones.size());  // del tramo
                out.bones.push_back(rigid_to_world);
            }
        }
        draw.bone_entries =
            static_cast<std::uint32_t>(bones.size()) + (draw.per_submesh ? 1u : 0u);
        // Sombra del arma en primera persona (RM2-capas): una copia con el
        // transform real (sus huesos son los mismos, en el espacio del
        // modelo) que solo dibujan los mapas de sombras. Como un animado: va
        // en las cascadas cada frame y sin las cajas por cluster (las del
        // actor estan en el sitio del viewmodel).
        if (viewmodel_shadows && draw.viewmodel && actor.cast_shadows) {
            out.viewmodel_shadows.push_back(static_cast<std::uint32_t>(k));  // la copia, al juntar
        }
    };
    ActorListView list_view;
    if (persistent) {
        list_view.camera_position = camera_position;
        list_view.pixels_per_unit = pixels_per_unit;
        list_view.texel_pixels_per_meter = texel_pixels_per_meter;
        list_view.cull_pixels = cull_pixels;
        list_view.orthographic = lod_camera.orthographic();
        // Lo que decide como se dibuja cualquiera, aparte de lo suyo.
        for (const std::uint64_t part :
             {static_cast<std::uint64_t>(culling_mask), static_cast<std::uint64_t>(viewmodel.layers),
              static_cast<std::uint64_t>(viewmodel_on) | static_cast<std::uint64_t>(viewmodel_shadows) << 1 |
                  static_cast<std::uint64_t>(virtual_views) << 2 | static_cast<std::uint64_t>(lod_fades) << 3 |
                  static_cast<std::uint64_t>(skinned_pass_.tessellationEnabled()) << 4 | static_cast<std::uint64_t>(psx()) << 5 |
                  static_cast<std::uint64_t>(psxNow()) << 6 | static_cast<std::uint64_t>(drawRecordLightmaps()) << 7 |
                  static_cast<std::uint64_t>(actor_detail_) << 8,
              static_cast<std::uint64_t>(lightmap_atlas_.layers()) << 32 | static_cast<std::uint32_t>(psx_.triangles)}) {
            list_view.key = (list_view.key ^ part) * 0x9FB21C651E98DF25ull + 1u;
        }
        const ActorListView::Build build = build_actor;
        list_view.build = &build;
        if (actorCheckWanted()) checkPersistentActors(scene, UINT32_MAX, list_view);  // (lo de antes, para comparar)
        updatePersistentActors(scene, list_view, set_changes);
        if (actorCheckWanted()) checkPersistentActors(scene, frame_index, list_view);
        list_view.build = nullptr;
    } else {
        std::optional<core::CpuZone> list_step;  // (cada paso, su zona en Insights)
        list_step.emplace("Lista: en orden");
        ActorListScratch& list = actorListScratch();
        list.prep.clear();
        for (const scene::Actor& actor : scene.actors()) {
            if (actor.model >= skinned_models_.size()) {
                continue;  // Modelo sin subir a la GPU.
            }
            // Lo grande que se ve (pixeles): decide si el modelo sigue en la GPU.
            // Un modelo "solo base de variantes" lo mide siempre: sube cuando una
            // instancia lo dibuja, aunque el streaming este apagado.
            if (model_streaming_ || scene.variantBaseOnly(actor.model)) {
                if (model_pixels_.size() <= actor.model) model_pixels_.resize(actor.model + 1, 0.0f);
                const float distance = std::max(core::length(actor.bounds_center - camera_position), 0.01f);
                const float pixels = actor.bounds_radius * pixels_per_unit / distance;
                model_pixels_[actor.model] = std::max(model_pixels_[actor.model], pixels);
            }
            if (texture_streaming_) {
                if (model_texel_need_.size() <= actor.model) model_texel_need_.resize(actor.model + 1, 0.0f);
                const float need = texelNeed(actor, camera_position, texel_pixels_per_meter, lod_camera.orthographic());
                model_texel_need_[actor.model] = std::max(model_texel_need_[actor.model], need);
            }
            if (!modelResident(actor.model)) {
                continue;  // Fuera de la GPU (streaming): vuelve en cuanto se acerque.
            }
            // NOCHE-PERF: movil, mas alla de la distancia de los actores (la de los
            // bloques: no hay suelo detras), fuera del todo (dibujo y sombra).
            if (far_cut2 > 0.0f) {
                const Vec3 to = actor.bounds_center - camera_position;
                const float reach = far_cut + actor.bounds_radius;
                if (to.x * to.x + to.y * to.y + to.z * to.z > reach * reach) {
                    ++culled_far_;
                    continue;
                }
            }

            const auto actor_index = static_cast<std::uint32_t>(&actor - scene.actors().data());
            // El mismo actor en el frame anterior (vista principal): casi siempre
            // en el siguiente hueco; si el orden cambio, por la tabla.
            const std::uint64_t identity = actor.id != 0 ? actor.id : (kIndexIdentity | actor_index);
            std::uint32_t before_index = UINT32_MAX;
            if (main_view) {
                std::uint32_t found = UINT32_MAX;
                if (motion_cursor < previous_actor_motion_.size() && previous_actor_motion_[motion_cursor].id == identity) {
                    found = motion_cursor;
                } else if (!previous_actor_motion_.empty()) {
                    if (!previous_motion_lookup_ready_) {
                        previous_motion_lookup_.reserve(previous_actor_motion_.size());
                        for (std::uint32_t k = 0; k < previous_actor_motion_.size(); ++k) {
                            previous_motion_lookup_.try_emplace(previous_actor_motion_[k].id, k);
                        }
                        previous_motion_lookup_ready_ = true;
                    }
                    if (const auto it = previous_motion_lookup_.find(identity); it != previous_motion_lookup_.end()) {
                        found = it->second;
                    }
                }
                if (found != UINT32_MAX && previous_motion_matched_[found] == 0) {
                    previous_motion_matched_[found] = 1;
                    before_index = found;
                    motion_cursor = found + 1;
                }
            }
            // Formas de mezcla: tambien en orden (sus instancias van en el orden
            // de los actores).
            const std::uint32_t morph =
                actor.blend_weights.empty() ? UINT32_MAX : addMorphInstance(scene, actor, identity, main_view);
            list.prep.push_back(ActorListPrep{actor_index, before_index, identity, morph});
        }

        // --- 2) Cada tramo en paralelo (solo lee lo comun; escribe su hueco de
        // actor_draws_ y actor_motion_ y sus listas) ---
        list_step.reset();
        list_step.emplace("Lista: tramos (hilos)");
        const std::size_t prepared = list.prep.size();
        actor_draws_.resize(prepared);
        if (main_view) actor_motion_.resize(prepared);
        const std::size_t chunk_count = (prepared + ActorListScratch::kChunk - 1) / ActorListScratch::kChunk;
        if (list.chunks.size() < chunk_count) list.chunks.resize(chunk_count);
        const auto build_chunk = [&](std::size_t c) {
            ActorListChunk& out = list.chunks[c];
            out.clear();
            const std::size_t first = c * ActorListScratch::kChunk;
            const std::size_t last = std::min(prepared, first + ActorListScratch::kChunk);
            for (std::size_t k = first; k < last; ++k) {
                const ActorListPrep& prep = list.prep[k];
                build_actor(out, prep, actor_draws_[k], main_view ? &actor_motion_[k] : nullptr,
                            prep.before != UINT32_MAX ? &previous_actor_motion_[prep.before] : nullptr, previous_submesh_bounds_,
                            previous_lod_bounds_, static_cast<std::uint32_t>(k));
            }
        };
        core::parallelFor(chunk_count, 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t c = begin; c < end; ++c) build_chunk(c);
        });

        // --- 3) Los tramos, en orden, a las listas del frame ---
        list_step.reset();
        list_step.emplace("Lista: juntar");
        // Donde empieza cada tramo en los huesos y en las cajas.
        std::size_t bone_total = 0;
        std::size_t box_total = 0;
        std::size_t lod_box_total = 0;
        for (std::size_t c = 0; c < chunk_count; ++c) {
            ActorListChunk& out = list.chunks[c];
            out.bone_base = bone_total;
            out.box_base = box_total;
            out.lod_box_base = lod_box_total;
            bone_total += out.bones.size();
            box_total += out.submesh_bounds.size();
            lod_box_total += out.lod_bounds.size();
        }
        bone_staging_.resize(bone_total);
        submesh_bounds_.resize(box_total);
        lod_bounds_.resize(lod_box_total);
        // Huesos y cajas a su sitio y los indices de cada dibujo (y de su
        // registro) corregidos: cada tramo en lo suyo, en paralelo.
        core::parallelFor(chunk_count, 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t c = begin; c < end; ++c) {
                const ActorListChunk& out = list.chunks[c];
                std::copy(out.bones.begin(), out.bones.end(), bone_staging_.begin() + static_cast<std::ptrdiff_t>(out.bone_base));
                std::copy(out.submesh_bounds.begin(), out.submesh_bounds.end(),
                          submesh_bounds_.begin() + static_cast<std::ptrdiff_t>(out.box_base));
                std::copy(out.lod_bounds.begin(), out.lod_bounds.end(),
                          lod_bounds_.begin() + static_cast<std::ptrdiff_t>(out.lod_box_base));
                const auto bone_base = static_cast<std::uint32_t>(out.bone_base);
                const auto box_base = static_cast<std::uint32_t>(out.box_base);
                const auto lod_box_base = static_cast<std::uint32_t>(out.lod_box_base);
                const std::size_t first = c * ActorListScratch::kChunk;
                const std::size_t last = std::min(prepared, first + ActorListScratch::kChunk);
                for (std::size_t k = first; k < last; ++k) {
                    ActorDraw& draw = actor_draws_[k];
                    draw.bone_offset += bone_base;
                    if (draw.lod_fade_slot != UINT32_MAX) draw.lod_fade_slot += bone_base;
                    if (draw.lod0_bounds) draw.first_bounds += box_base;
                    if (draw.per_submesh && draw.lod > 0) draw.first_lod_bounds += lod_box_base;
                    if (main_view) {
                        actor_motion_[k].first_bounds = draw.first_bounds;
                        actor_motion_[k].first_lod_bounds = draw.first_lod_bounds;
                    }
                }
            }
        });
        // Lo demas en serie y en orden: los fundidos de LOD, los clusteres a sus
        // lotes (buscados o creados como antes, actor a actor), las esferas que
        // se movieron, las cuentas y las sombras del arma en primera persona.
        for (std::size_t c = 0; c < chunk_count; ++c) {
            const ActorListChunk& out = list.chunks[c];
            const auto bone_base = static_cast<std::uint32_t>(out.bone_base);
            for (const ActorListFade& fade : out.fades) {
                if (fade.erase) {
                    lod_fades_.erase(fade.identity);
                } else {
                    lod_fades_.insert_or_assign(fade.identity, fade.value);
                }
            }
            for (const ActorListCluster& item : out.clusters) {
                const SkinnedModel& model = skinned_models_[item.model];
                if (item.kind == ActorListCluster::kFadeInMark) {
                    // Los lotes del nivel que entra de un fundido: con recorte (si ya hay).
                    if (batch_first_[item.model] == UINT32_MAX) continue;
                    const std::uint32_t batch_index = batch_of_group_[batch_first_[item.model] + item.group];
                    if (batch_index != UINT32_MAX) draw_batches_[batch_index].dissolve = true;
                    continue;
                }
                // Lote del (modelo, grupo): por indice, sin tabla hash.
                if (batch_first_[item.model] == UINT32_MAX) {
                    batch_first_[item.model] = static_cast<std::uint32_t>(batch_of_group_.size());
                    batch_of_group_.resize(batch_of_group_.size() + model.drawGroups().size(), UINT32_MAX);
                }
                std::uint32_t& batch_index = batch_of_group_[batch_first_[item.model] + item.group];
                if (batch_index == UINT32_MAX) {
                    batch_index = static_cast<std::uint32_t>(draw_batches_.size());
                    // El nivel que sale de un fundido, si el que entra no usa su
                    // grupo, lo crea sin meshlets (por vertices: tambien recorta).
                    const bool mesh = item.kind == ActorListCluster::kDraw && item.mesh_candidate;
                    draw_batches_.push_back(DrawBatch{item.model, item.group, 0, 0, mesh, mesh && item.closed});
                    draw_batches_.back().lod = item.lod;
                }
                DrawBatch& cluster_batch = draw_batches_[batch_index];
                GpuCluster cluster = item.cluster;
                cluster.instance += bone_base;
                if (item.kind == ActorListCluster::kFadeOut) {
                    // Lote por mesh shaders (el del nivel que entra): el que sale
                    // va con sus meshlets. Su pipeline usa skinned.frag con el
                    // recorte puesto (kAlphaCutout), asi que la trama vale igual.
                    // Antes no entraba y el que entra se recortaba solo: el modelo
                    // se vaciaba y se rellenaba en cada cambio de LOD (parpadeo).
                    if (cluster_batch.mesh) {
                        const SkinnedModel::MeshletRange range = model.meshletRanges(item.lod)[item.submesh];
                        if (range.count == 0) continue;
                        cluster.first_meshlet = range.first;
                        cluster.meshlet_count = range.count;
                        cluster.mesh = 1;
                        cluster_batch.closed = cluster_batch.closed && item.closed;
                    }
                    ++cluster_batch.capacity;
                    cluster_batch.dissolve = true;
                } else {
                    ++cluster_batch.capacity;
                    cluster_batch.closed = cluster_batch.closed && item.closed;
                    cluster_batch.dissolve = cluster_batch.dissolve || item.tint_dissolve;
                    if (cluster_batch.mesh) {
                        const SkinnedModel::MeshletRange range = model.meshletRanges(item.lod)[item.submesh];
                        cluster.first_meshlet = range.first;
                        cluster.meshlet_count = range.count;
                        cluster.mesh = 1;
                    }
                }
                cluster.group = batch_index;
                grow_batch_bounds(cluster_batch, cluster);
                gpu_clusters_.push_back(cluster);
            }
            moved_spheres_.insert(moved_spheres_.end(), out.moved_spheres.begin(), out.moved_spheres.end());
            moved_sphere_animated_.insert(moved_sphere_animated_.end(), out.moved_animated.begin(), out.moved_animated.end());
            set_changes += out.set_changes;
            viewmodel_draws_ += out.viewmodel_draws;
            culled_small_ += out.culled_small;
            culled_detail_shadows_ += out.culled_detail_shadows;
            lod_actors_ += out.lod_actors;
            lod_triangles_ += out.lod_triangles;
            // Sombra del arma en primera persona (RM2-capas): una copia con el
            // transform real (sus huesos son los mismos, en el espacio del
            // modelo) que solo dibujan los mapas de sombras. Como un animado: va
            // en las cascadas cada frame y sin las cajas por cluster (las del
            // actor estan en el sitio del viewmodel).
            for (const std::uint32_t k : out.viewmodel_shadows) {
                const ActorDraw& source = actor_draws_[k];
                const scene::Actor& actor = scene.actors()[source.scene_actor];
                ActorDraw shadow = source;
                shadow.transform = actor.transform;
                shadow.bounds_center = actor.bounds_center;
                shadow.bounds_radius = actor.bounds_radius;
                shadow.per_submesh = false;
                shadow.viewmodel = false;
                shadow.cast_shadows = true;
                shadow.shadows_only = true;
                shadow.lod_fade_slot = UINT32_MAX;
                shadow.shadow_lod = shadow.lod;
                viewmodel_shadow_draws_.push_back(shadow);
            }
        }

        list_step.reset();
        // Los que salieron (ya no estan, o no estan en la GPU): solo su esfera.
        if (main_view) {
            for (std::size_t k = 0; k < previous_actor_motion_.size(); ++k) {
                if (previous_motion_matched_[k] != 0) continue;
                ++set_changes;
                const ActorMotion& gone = previous_actor_motion_[k];
                if (!gone.cast_shadows) continue;
                moved_spheres_.push_back(toVec4(gone.center, gone.radius));
                moved_sphere_animated_.push_back(gone.animated || gone.mobile);
            }
        }
    }
    if (!persistent) fillDrawLites();
    gatherAnimatedCasters();
    list_zone.reset();
    if (main_view) {
        // La sombra del arma en primera persona (RM2-capas) se mueve con la
        // camara: sus esferas de ahora y del frame anterior redibujan las
        // luces locales que toca (como un animado).
        for (const core::Vec4& sphere : viewmodel_shadow_spheres_) {
            moved_spheres_.push_back(sphere);
            moved_sphere_animated_.push_back(true);
        }
        viewmodel_shadow_spheres_.clear();
        for (const ActorDraw& shadow : viewmodel_shadow_draws_) {
            viewmodel_shadow_spheres_.push_back(toVec4(shadow.bounds_center, shadow.bounds_radius));
            moved_spheres_.push_back(viewmodel_shadow_spheres_.back());
            moved_sphere_animated_.push_back(true);
        }
    }

    // --- Vectores de movimiento: cada matriz del frame anterior, en el mundo ---
    // Van detras de las de este frame (el shader suma motion_offset_). Un
    // actor nuevo (o con otro modelo) no se movio: usa las de ahora. (La lista
    // conservada ya las lleva en su sitio.)
    if (!persistent) {
        CR_FX_ZONE("Huesos del frame anterior");
        // (Con la principal por la lista conservada, aqui solo llegan las otras
        // vistas: si hace un rato de la ultima, no es "el frame anterior".)
        if (other_bones_frame_ + 1 < lod_fade_frame_) last_bone_ranges_.clear();
        other_bones_frame_ = lod_fade_frame_;
        const std::size_t count = bone_staging_.size();
        std::vector<core::Mat4>& world_now = world_bones_now_;
        std::vector<BoneRange>& ranges_now = bone_ranges_now_;
        world_now.resize(count);  // todo se escribe abajo: no hace falta ponerlo a cero
        ranges_now.resize(actor_draws_.size());
        // Cada dibujo escribe solo sus huecos: en paralelo (v31-hilos).
        core::parallelFor(actor_draws_.size(), 512, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                const ActorDraw& draw = actor_draws_[i];
                const std::uint32_t bones_only = draw.bone_entries - (draw.per_submesh ? 1u : 0u);
                for (std::uint32_t k = 0; k < bones_only; ++k) {
                    world_now[draw.bone_offset + k] = draw.transform * bone_staging_[draw.bone_offset + k];
                }
                if (draw.per_submesh) {
                    world_now[draw.bone_offset + bones_only] = bone_staging_[draw.bone_offset + bones_only];
                }
                ranges_now[i] = BoneRange{draw.model, draw.bone_offset, draw.bone_entries, draw.id};
            }
        });
        bone_staging_.resize(count * 2);
        // El mismo actor el frame anterior, por identidad (no por su posicion
        // en la lista: si entraba o salia uno, los de detras leian las
        // matrices de otro y sus vectores de movimiento saltaban). Casi
        // siempre en el siguiente hueco; si el orden cambio, por la tabla.
        std::uint32_t bone_cursor = 0;
        bool bone_lookup_ready = false;
        // Primero, en serie, de donde sale cada uno (el cursor sigue el orden);
        // las copias, despues y en paralelo (v31-hilos).
        std::vector<std::uint32_t>& sources = bone_sources_scratch_;
        sources.assign(actor_draws_.size(), UINT32_MAX);
        for (std::size_t i = 0; i < actor_draws_.size(); ++i) {
            const BoneRange& now = ranges_now[i];
            std::uint32_t p = UINT32_MAX;
            if (bone_cursor < last_bone_ranges_.size() && last_bone_ranges_[bone_cursor].id == now.id) {
                p = bone_cursor;
            } else if (!last_bone_ranges_.empty()) {
                if (!bone_lookup_ready) {
                    last_bone_lookup_.clear();
                    last_bone_lookup_.reserve(last_bone_ranges_.size());
                    for (std::uint32_t k = 0; k < last_bone_ranges_.size(); ++k) {
                        last_bone_lookup_.try_emplace(last_bone_ranges_[k].id, k);
                    }
                    bone_lookup_ready = true;
                }
                if (const auto it = last_bone_lookup_.find(now.id); it != last_bone_lookup_.end()) p = it->second;
            }
            if (p != UINT32_MAX) bone_cursor = p + 1;
            const bool same = p != UINT32_MAX && last_bone_ranges_[p].model == now.model &&
                              last_bone_ranges_[p].count == now.count &&
                              last_bone_ranges_[p].start + now.count <= last_world_bones_.size();
            if (same) sources[i] = p;
        }
        core::parallelFor(actor_draws_.size(), 512, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                const BoneRange& now = ranges_now[i];
                const std::uint32_t p = sources[i];
                for (std::uint32_t k = 0; k < now.count; ++k) {
                    bone_staging_[count + now.start + k] =
                        p != UINT32_MAX ? last_world_bones_[last_bone_ranges_[p].start + k] : world_now[now.start + k];
                }
            }
        });
        // Fundido de LOD: el hueco del nivel que sale, con la matriz de ahora y
        // la del frame anterior de su instancia (mismos vectores de movimiento).
        for (const ActorDraw& draw : actor_draws_) {
            if (draw.lod_fade_slot == UINT32_MAX || draw.bone_entries == 0) continue;
            const std::size_t own = static_cast<std::size_t>(draw.bone_offset) + draw.bone_entries - 1;
            if (draw.lod_fade_slot >= count || own >= count) continue;
            world_now[draw.lod_fade_slot] = world_now[own];
            bone_staging_[count + draw.lod_fade_slot] = bone_staging_[count + own];
        }
        std::swap(last_world_bones_, world_bones_now_);
        std::swap(last_bone_ranges_, bone_ranges_now_);
        motion_offset_ = static_cast<std::uint32_t>(count);
    }
    collectVirtualDraws();
    // Formas de mezcla: detras, las posiciones del frame anterior (morph.comp).
    reserveMorphPrevious();

    // Lotes ordenados por modelo (y material): menos cambios de buffers de
    // vertices al dibujarlos. Luego sus huecos de comando, seguidos.
    std::optional<core::CpuZone> batch_zone;
    batch_zone.emplace("Lotes y clusteres");
    if (persistent) {
        uploadPersistentClusters(frame_index);
    } else {
        std::vector<std::uint32_t> order(draw_batches_.size());
        for (std::uint32_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
            const DrawBatch& x = draw_batches_[a];
            const DrawBatch& y = draw_batches_[b];
            return x.model != y.model ? x.model < y.model : x.group < y.group;
        });
        std::vector<std::uint32_t> remap(draw_batches_.size());
        std::vector<DrawBatch> sorted;
        sorted.reserve(draw_batches_.size());
        std::uint32_t slot_count = 0;
        for (std::uint32_t i = 0; i < order.size(); ++i) {
            remap[order[i]] = i;
            DrawBatch batch = draw_batches_[order[i]];
            batch.first_slot = slot_count;
            slot_count += batch.capacity;
            sorted.push_back(batch);
        }
        draw_batches_.swap(sorted);
        for (GpuCluster& cluster : gpu_clusters_) {
            cluster.group = remap[cluster.group];
            cluster.first_slot = draw_batches_[cluster.group].first_slot;
        }
        const auto group_count = static_cast<std::uint32_t>(draw_batches_.size());

        // Modo compatible (moviles): el escenario se dibuja con el culling de la
        // CPU (drawCpuActors), sin comandos indirectos generados en la GPU: varios
        // drivers de movil no aplican bien su firstInstance y el culling usa 5
        // storage buffers (el minimo garantizado es 4).
        if (device_.compatMode()) {
            gpu_clusters_.clear();
            draw_batches_.clear();
        }
        draw_slot_count_ = slot_count;
        draw_batch_order_.resize(draw_batches_.size());
        for (std::uint32_t i = 0; i < draw_batch_order_.size(); ++i) draw_batch_order_[i] = i;  // (ya ordenados)
        {
            const auto culling_start = std::chrono::steady_clock::now();
            gpu_culling_.setClusters(device_, frame_index, gpu_clusters_, group_count, slot_count,
                                     camera_buffers_);
            forgetPersistentUploads(frame_index);
            frame_timings_.culling_ms +=
                std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - culling_start).count();
        }
    }

    // Escala de los niveles de detalle de los arboles: sus distancias son
    // las de 1080p con 60 grados; con menos pixeles (vista del editor,
    // resolucion interna baja) o si el presupuesto sube el error permitido de
    // los LODs, cambian antes de nivel.
    {
        constexpr float kReferencePixelsPerUnit = 935.3f;  // 1080 / 2 / tan(30)
        const float error = std::max(post_.lod_pixel_error, 0.05f);
        foliage_lod_scale_ = std::clamp(pixels_per_unit / kReferencePixelsPerUnit / error, 0.25f, 2.0f);
        foliage_pass_.setLodScale(foliage_lod_scale_);
    }
    batch_zone.reset();

    // La escena de rayos: los escenarios (rigidos) que conoce, el terreno y
    // los arboles cercanos. Solo si se usa el trazado; si lleva un rato sin
    // usarse, se libera (su memoria de video).
    if (!persistent || tlas_marks_) {
        for (ActorDraw& draw : actor_draws_) draw.in_tlas = false;
        if (persistent) tlas_marks_ = false;
    }
    rt_shadow_casters_complete_ = false;
    if (rayTracingWanted() && !isolated()) {
        tlas_marks_ = true;
        rt_idle_ = false;
        // Personajes animados en la TLAS: como mucho los kRtSkinnedActors mas
        // cercanos (cada uno, su piel en la GPU y el reajuste de su BLAS cada
        // frame). Los fundidos del todo no entran.
        constexpr std::size_t kRtSkinnedActors = 32;
        constexpr float kRtMinOpacity = 0.01f;
        // Capas con sombra de cada luz (RM2-capas): las instancias que alguna
        // quita llevan otra mascara (scene::rtInstanceMask) y los rayos de esa
        // luz no las ven. Sin capas propias en ninguna luz, nada cambia.
        rt_shadow_layers_ = scene::RtShadowLayers{};
        rt_shadow_layers_.sun = scene.lights().sun.shadow_layers;
        for (const scene::PointLight& light : scene.lights().points) {
            if (light.cast_shadows) rt_shadow_layers_.addLocal(light.shadow_layers);
        }
        for (const scene::SpotLight& light : scene.lights().spots) {
            if (light.enabled && light.cast_shadows) rt_shadow_layers_.addLocal(light.shadow_layers);
        }
        std::vector<RayTracing::Instance> instances;
        std::vector<std::uint32_t> rigid_draws;  // el actor de cada instancia rigida
        std::vector<std::pair<float, std::uint32_t>> skinned_draws;  // (distancia^2, actor)
        for (std::uint32_t d = 0; d < actor_draws_.size(); ++d) {
            const ActorDraw& draw = actor_draws_[d];
            if (draw.viewmodel) continue;  // el arma en primera persona no esta en el mundo de los rayos
            const bool skinned = !draw.per_submesh && (draw.bone_entries > 1 || draw.morph != UINT32_MAX) &&
                                 draw.opacity > kRtMinOpacity;
            // Uno que no tenia instancias al construirla (no entro): se apunta
            // en rt_scene_used_ y prepareRayTracingScene lo anade solo
            // (addModel: su BLAS, sin rehacer la escena). Se queda apuntado
            // aunque deje de dibujarse (con celdas que salen y vuelven). Los
            // animados tambien: sus triangulos y materiales los usa su BLAS
            // deformada.
            if (draw.per_submesh || skinned) {
                if (draw.model >= rt_scene_used_.size()) rt_scene_used_.resize(draw.model + 1, false);
                rt_scene_used_[draw.model] = true;
            }
            if (skinned && draw.model < ray_traced_models_) {
                const Vec3 offset = draw.bounds_center - camera_position;
                skinned_draws.emplace_back(core::dot(offset, offset), d);
            }
            // Los que aun no estan en la escena no tienen BLAS (setInstances
            // los salta); de ray_traced_models_ en adelante ni fila propia.
            if (draw.per_submesh && draw.model < ray_traced_models_) {
                // Sin sombra (Proyectar sombras = No): los rayos de sombra no lo
                // ven, como los mapas de sombras (los mandos de VR dejaban sombra).
                instances.push_back(RayTracing::Instance{
                    draw.model, draw.transform * bone_staging_[draw.bone_offset],
                    scene::rtInstanceMask(draw.cast_shadows ? RayTracing::kMaskScenery : RayTracing::kMaskNoShadow,
                                          draw.layers, rt_shadow_layers_)});
                rigid_draws.push_back(d);
            }
        }
        const auto rt_start = std::chrono::steady_clock::now();
        prepareRayTracingScene(scene, instances);
        const auto tlas_start = std::chrono::steady_clock::now();
        // Los personajes, los mas cercanos primero.
        if (skinned_draws.size() > kRtSkinnedActors) {
            std::nth_element(skinned_draws.begin(), skinned_draws.begin() + kRtSkinnedActors, skinned_draws.end());
            skinned_draws.resize(kRtSkinnedActors);
        }
        std::sort(skinned_draws.begin(), skinned_draws.end());
        std::vector<RayTracing::SkinnedInstance> skinned_instances;
        skinned_instances.reserve(skinned_draws.size());
        for (const auto& [distance, d] : skinned_draws) {
            const ActorDraw& draw = actor_draws_[d];
            RayTracing::SkinnedInstance skinned{};
            skinned.model = draw.model;
            skinned.id = draw.id;
            skinned.transform = draw.transform;
            skinned.bones = bone_staging_.data() + draw.bone_offset;
            skinned.bone_count = draw.bone_entries;
            skinned.data = draw.model < scene.models().size() ? scene.models()[draw.model].get() : nullptr;
            if (draw.morph < morph_instances_.size()) skinned.morph_base = morph_instances_[draw.morph].vertex_base;
            // Los que se ven pequenos (un cuerpo de 2 m a mas de 25), cada 2, 3
            // o 4 frames: sus rayos no enseñan una postura de hace 30 ms.
            const float seen = draw.bounds_radius / std::max(std::sqrt(distance), 0.01f);
            skinned.interval = seen > 0.04f ? 1u : seen > 0.018f ? 2u : seen > 0.009f ? 3u : 4u;
            // Con sombra: tambien el bit de los escenarios (los rayos de sombra
            // del sol los ven sin cambiar su mascara).
            skinned.mask = scene::rtInstanceMask(
                draw.cast_shadows ? static_cast<std::uint8_t>(RayTracing::kMaskScenery | RayTracing::kMaskCharacter)
                                  : RayTracing::kMaskNoShadow,
                draw.layers, rt_shadow_layers_);
            skinned_instances.push_back(skinned);
        }
        std::vector<std::uint8_t> skinned_in_tlas;
        ray_tracing_.setSkinnedInstances(skinned_instances, skinned_in_tlas);
        ray_tracing_.setInstances(device_, instances);
        // Quien esta en la TLAS de este frame (ActorDraw::in_tlas) y si lo
        // esta todo lo que proyecta sombra (rt_shadow_casters_complete_: las
        // sombras por rayos sustituyen a los mapas). Conservador: cualquier
        // actor con sombra que falte (sin BLAS aun, personaje sin hueco,
        // animado sin esqueleto) lo deja en false.
        for (const std::uint32_t d : rigid_draws) {
            actor_draws_[d].in_tlas = ray_tracing_.instanceReady(actor_draws_[d].model);
        }
        for (std::size_t i = 0; i < skinned_draws.size() && i < skinned_in_tlas.size(); ++i) {
            actor_draws_[skinned_draws[i].second].in_tlas = skinned_in_tlas[i] != 0;
        }
        // Tambien lo que no son actores: los bloques de voxeles no entran en la
        // escena de rayos y de la vegetacion solo los arboles cercanos. Con
        // cualquiera de los dos en la escena, los rayos no ven todo lo que
        // proyecta sombra y no pueden sustituir a los mapas (sin esto, un
        // mundo de bloques perdia las sombras de las hojas y del terreno).
        // (RM2-capas) Tampoco con varias mascaras de capas distintas en las luces
        // locales (los rayos las juntan: ver scene::rtInstanceMask) ni con la
        // sombra del arma en primera persona (no esta en la escena de rayos).
        bool complete = ray_tracing_.ready() && voxel_pass_.empty() && foliage_pass_.empty() &&
                        rt_shadow_layers_.local.size() <= 1 && viewmodel_shadow_draws_.empty();
        for (const ActorDraw& draw : actor_draws_) {
            if (!complete) break;
            if (draw.cast_shadows && draw.opacity > kRtMinOpacity && !draw.in_tlas) complete = false;
        }
        rt_shadow_casters_complete_ = complete;
        frame_timings_.rt_scene_ms += std::chrono::duration<float, std::milli>(tlas_start - rt_start).count();
        frame_timings_.rt_tlas_ms +=
            std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - tlas_start).count();
    } else if (!rayTracingWanted() && ray_tracing_.sceneBuilt()) {
        const auto now = std::chrono::steady_clock::now();
        if (!rt_idle_) {
            rt_idle_ = true;
            rt_idle_since_ = now;
            // Con la VRAM llena, su medio giga hace falta ya (lo demas podria
            // estar saliendo a la memoria del PC).
            std::uint64_t used = 0, budget = 0;
            // En el pipeline PSX se guarda mas: al volver al realista sigue
            // valiendo y no se nota el cambio.
            rt_idle_wait_ = std::chrono::seconds(
                device_.videoMemory(used, budget) && used > budget / 100 * 85 ? 1 : psx() ? 120 : 10);
        } else if (now - rt_idle_since_ > rt_idle_wait_) {
            // Sin waitIdle: la escena y sus texturas las sueltan los frames en
            // vuelo (cola de retirada del dispositivo).
            ray_tracing_.releaseScene();
            if (rt_tree_albedo_) device_.retireAfterGpu({std::move(rt_tree_albedo_)});
            rt_tree_albedo_.reset();
            ray_traced_models_ = 0;
            rt_scene_dirty_ = true;
            rt_idle_ = false;
            std::cout << "[Vulkan] Escena de rayos liberada (sin usar)\n";
        }
    }

    // Actores anadidos o quitados: ya van como esferas movidas (solo lo que
    // tocan se redibuja). Si cambio casi todo (otra escena, el origen se
    // movio), como antes: las cascadas y las luces locales, enteras.
    if (main_view) {
        actor_set_changed_ = set_changes > 0;
        actor_set_reset_ = set_changes > 2048 || set_changes * 2 > std::max(actor_draws_.size(), std::size_t{1});
        if (actor_set_changed_) path_tracing_reset_ = true;
        if (actor_set_reset_) local_static_dirty_ = true;
    } else {
        // Otra vista: el registro es de la principal (y sus cascadas se
        // redibujan enteras de todos modos).
        actor_set_changed_ = false;
        actor_set_reset_ = false;
    }

    if (bone_staging_.empty()) {
        return;
    }

    if (persistent) {
        CR_FX_ZONE("Huesos a la GPU");
        uploadPersistentBones(frame_index);  // (y los registros por dibujo)
        if (actorCheckWanted() && lod_fade_frame_ % 5 == 0) checkPersistentUploads(frame_index);
        writeMorphFrame(frame_index);
        return;
    }
    {
        CR_FX_ZONE("Huesos a la GPU");
        ensureBoneCapacity(frame_index, bone_staging_.size());
        // En trozos de 256 KB repartidos entre los hilos (v31-hilos): con
        // miles de objetos son megas por frame a la memoria de la GPU.
        constexpr std::size_t kChunkBytes = 256 * 1024;
        const std::size_t bytes = sizeof(core::Mat4) * bone_staging_.size();
        const auto* source = reinterpret_cast<const std::byte*>(bone_staging_.data());
        const VulkanBuffer& target = bone_buffers_[frame_index];
        core::parallelFor((bytes + kChunkBytes - 1) / kChunkBytes, 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t chunk = begin; chunk < end; ++chunk) {
                const std::size_t offset = chunk * kChunkBytes;
                target.write(source + offset, std::min(kChunkBytes, bytes - offset), offset);
            }
        });
    }
    // Lightmap de cada instancia, en el hueco de su matriz (binding 8), y las
    // formas de mezcla del frame: su zona aparte (antes contaban como huesos).
    CR_FX_ZONE("Registros por dibujo");
    writeLightmapRecords(scene, frame_index);
    writeMorphFrame(frame_index);
}

bool VulkanRenderer::actorsTouch(const Vec3& light_position, float range) const {
    // Solo lo que se ha movido o se anima este frame (sus esferas de antes y
    // de ahora): lo estatico ya esta en la cache. Antes se miraban todos los
    // actores, asi que cualquier luz con un mueble al alcance se redibujaba
    // entera cada frame (y con el LOD de la camara: la sombra temblaba).
    for (const core::Vec4& sphere : moved_spheres_) {
        const float reach = range + sphere.w;
        const Vec3 offset = Vec3{sphere.x, sphere.y, sphere.z} - light_position;
        if (core::dot(offset, offset) <= reach * reach) {
            return true;
        }
    }
    return false;
}

namespace {
// Celda de la rejilla de actores (XZ) para una coordenada, y su cubo en la
// tabla (las celdas lejanas comparten cubo: lo que sobra lo descarta la prueba
// de la esfera de quien pregunta).
std::int64_t actorGridCell(float v, float cell) {
    return static_cast<std::int64_t>(std::floor(std::clamp(v / cell, -1.0e9f, 1.0e9f)));
}
std::uint32_t actorGridBucket(std::int64_t x, std::int64_t z, std::uint32_t buckets) {
    const auto h = (static_cast<std::uint32_t>(x) * 73856093u) ^ (static_cast<std::uint32_t>(z) * 19349663u);
    return h & (buckets - 1u);
}
}  // namespace

void VulkanRenderer::buildActorGrid() {
    // Ordenacion por cubetas (dos pasadas, sin reservar memoria nueva cada
    // frame): cada actor en la celda de su centro. Los grandes (mas que una
    // celda) van aparte y se miran siempre.
    actor_grid_ready_ = true;
    actor_grid_margin_ = 0.0f;
    actor_grid_start_.assign(kActorGridBuckets + 1, 0u);
    actor_grid_items_.clear();
    actor_grid_large_.clear();
    const auto in_grid = [](const DrawLite& draw) { return draw.radius <= kActorGridCell; };
    for (const DrawLite& draw : draw_lites_) {
        if ((draw.flags & kLiteCasts) == 0 || !in_grid(draw)) continue;
        const std::uint32_t bucket =
            actorGridBucket(actorGridCell(draw.center.x, kActorGridCell),
                            actorGridCell(draw.center.z, kActorGridCell), kActorGridBuckets);
        ++actor_grid_start_[bucket + 1];
        actor_grid_margin_ = std::max(actor_grid_margin_, draw.radius);
    }
    for (std::uint32_t b = 0; b < kActorGridBuckets; ++b) actor_grid_start_[b + 1] += actor_grid_start_[b];
    actor_grid_items_.resize(actor_grid_start_[kActorGridBuckets]);
    // Cursor de escritura de cada cubeta: el inicio (se recupera al final).
    std::vector<std::uint32_t>& cursor = actor_grid_query_;
    cursor.assign(actor_grid_start_.begin(), actor_grid_start_.end() - 1);
    for (std::uint32_t i = 0; i < draw_lites_.size(); ++i) {
        const DrawLite& draw = draw_lites_[i];
        if ((draw.flags & kLiteCasts) == 0) continue;
        if (!in_grid(draw)) {
            actor_grid_large_.push_back(i);
            continue;
        }
        const std::uint32_t bucket =
            actorGridBucket(actorGridCell(draw.center.x, kActorGridCell),
                            actorGridCell(draw.center.z, kActorGridCell), kActorGridBuckets);
        actor_grid_items_[cursor[bucket]++] = i;
    }
    cursor.clear();
}

const std::vector<std::uint32_t>& VulkanRenderer::actorsNear(const Vec3& position, float range) {
    if (!actor_grid_ready_) buildActorGrid();
    std::vector<std::uint32_t>& out = actor_grid_query_;
    out.clear();
    const float reach = std::max(range, 0.0f) + actor_grid_margin_;
    const std::int64_t x0 = actorGridCell(position.x - reach, kActorGridCell);
    const std::int64_t x1 = actorGridCell(position.x + reach, kActorGridCell);
    const std::int64_t z0 = actorGridCell(position.z - reach, kActorGridCell);
    const std::int64_t z1 = actorGridCell(position.z + reach, kActorGridCell);
    const std::int64_t cells = (x1 - x0 + 1) * (z1 - z0 + 1);
    if (cells >= static_cast<std::int64_t>(kActorGridBuckets / 2) ||
        cells >= static_cast<std::int64_t>(actor_draws_.size())) {
        // Luz enorme para la rejilla: todos (como antes).
        out.reserve(actor_draws_.size());
        for (std::uint32_t i = 0; i < actor_draws_.size(); ++i) out.push_back(i);
        return out;
    }
    for (std::int64_t x = x0; x <= x1; ++x) {
        for (std::int64_t z = z0; z <= z1; ++z) {
            const std::uint32_t bucket = actorGridBucket(x, z, kActorGridBuckets);
            out.insert(out.end(), actor_grid_items_.begin() + actor_grid_start_[bucket],
                       actor_grid_items_.begin() + actor_grid_start_[bucket + 1]);
        }
    }
    out.insert(out.end(), actor_grid_large_.begin(), actor_grid_large_.end());
    // En el orden de actor_draws_ (el de siempre: menos cambios de buffers) y
    // sin repetidos (dos celdas pueden caer en la misma cubeta).
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void VulkanRenderer::fillDrawLites() {
    draw_lites_.resize(actor_draws_.size());
    core::parallelFor(actor_draws_.size(), 2048, [&](std::size_t begin, std::size_t end) {
        for (std::size_t d = begin; d < end; ++d) draw_lites_[d] = liteOf(actor_draws_[d]);
    });
}

void VulkanRenderer::gatherAnimatedCasters() {
    animated_casters_.clear();
    for (std::uint32_t d = 0; d < draw_lites_.size(); ++d) {
        const std::uint32_t flags = draw_lites_[d].flags;
        if ((flags & kLiteCasts) != 0 && (flags & (kLiteRigid | kLiteMobile)) != kLiteRigid) animated_casters_.push_back(d);
    }
}

const std::vector<std::uint32_t>& VulkanRenderer::shadowCasters(float texel_world_size, ShadowActors which,
                                                                std::uint32_t layer_mask) {
    const int drawing = shadow_cascade_drawing_;
    const bool sliced = shadow_slices_valid_ && drawing >= 0 && drawing < static_cast<int>(scene::kShadowCascadeCount);
    const std::uint32_t slice = sliced ? static_cast<std::uint32_t>(drawing) : 0u;
    const core::Frustum& slice_view = shadow_slice_frustums_[slice];
    const float pad = shadow_slice_pad_[slice];
    // (En los niveles lejanos, texel y medio: lo menudo es ruido.)
    const float min_radius = texel_world_size * (drawing >= static_cast<int>(scene::kShadowCascadeCount)
                                                     ? std::max(budget_.shadowMinTexels(), 1.5f)
                                                     : budget_.shadowMinTexels());
    const auto casts = [&](const DrawLite& lite) {
        constexpr std::uint32_t kNeeded = kLiteCasts | kLiteShown;
        if ((lite.flags & kNeeded) != kNeeded || !scene::layersVisible(lite.layers, layer_mask)) return false;
        const bool rigid = (lite.flags & kLiteRigid) != 0;
        const bool still = rigid && (lite.flags & kLiteMobile) == 0;
        if (which == ShadowActors::Solid) {
            // Ni lo menudo ni lo que cae fuera del mapa (asi no se recorre la ciudad entera).
            if (lite.radius < (rigid ? 0.3f : kShelterRadius)) return false;
            const float reach = rain_map_half_ * 1.415f + lite.radius +
                                rain_map_height_ * 0.5f * (std::abs(rain_lean_.x) + std::abs(rain_lean_.z));
            const float dx = lite.center.x - rain_map_center_.x, dz = lite.center.z - rain_map_center_.z;
            if (dx * dx + dz * dz > reach * reach) return false;
        } else if (which != ShadowActors::All && (which == ShadowActors::Animated) == still) {
            return false;
        }
        if (rigid && texel_world_size > 0.0f && lite.radius < min_radius) return false;
        if (!still && drawing >= 0 &&
            !animatedShadowInCascade(lite.center, lite.radius, static_cast<std::uint32_t>(drawing))) {
            return false;
        }
        if (!sliced) return true;
        const float reach = shadowSweep(slice, lite.center.y + lite.radius);
        return slice_view.intersectsSwept(lite.center, lite.center + shadow_light_travel_ * reach, lite.radius + pad);
    };
    constexpr std::size_t kDraws = 2048;  // por tramo
    const std::size_t count = draw_lites_.size();
    const std::size_t chunks = (count + kDraws - 1) / kDraws;
    if (shadow_caster_chunks_.size() < chunks) shadow_caster_chunks_.resize(chunks);
    core::parallelFor(chunks, 1, [&](std::size_t begin, std::size_t end) {
        for (std::size_t c = begin; c < end; ++c) {
            std::vector<std::uint32_t>& out = shadow_caster_chunks_[c];
            out.clear();
            const std::size_t last = std::min(count, (c + 1) * kDraws);
            for (std::size_t d = c * kDraws; d < last; ++d) {
                if (casts(draw_lites_[d])) out.push_back(static_cast<std::uint32_t>(d));
            }
        }
    });
    shadow_casters_.clear();
    for (std::size_t c = 0; c < chunks; ++c) {
        shadow_casters_.insert(shadow_casters_.end(), shadow_caster_chunks_[c].begin(), shadow_caster_chunks_[c].end());
    }
    return shadow_casters_;
}

bool VulkanRenderer::animatedShadowInCascade(const Vec3& center, float radius, std::uint32_t cascade) const {
    // Los pixeles a una profundidad de vista leen la cascada de ese tramo:
    // la sombra de un animado solo hace falta en los tramos donde puede caer
    // (su esfera mas lo larga que es su sombra con este sol), con margen. Los
    // tramos son los de cascades_ (este frame): el margen (10-15 % del corte
    // y 1 m) cubre lo que la camara se haya movido desde que la cascada se
    // dibujo (se fuerza a redibujar al pasar del 10 % de su alcance).
    if (cascade >= scene::kShadowCascadeCount) return animatedShadowFar(center, radius, far_animated_.texel_world_size);
    const float from = cascade == 0 ? 0.0f : cascades_.cascade(cascade - 1).split_distance * 0.85f;
    const float to = cascades_.cascade(cascade).split_distance * 1.15f;
    const float depth = core::dot(center - shadow_view_position_, shadow_view_forward_);
    const float reach = radius * (1.0f + 2.0f * shadow_length_per_meter_) + 1.0f;
    return depth + reach >= from && depth - reach <= to;
}

std::uint32_t VulkanRenderer::chooseLod(const SkinnedModel& model, const core::Mat4& to_world,
                                        const core::Vec3& center, float radius,
                                        const core::Vec3& camera_position, float pixels_per_unit,
                                        float pixel_limit, std::uint32_t current, BoxShape shape) const {
    // Escala mayor del objeto: el error del LOD esta en unidades del modelo.
    const auto column = [&](int c) {
        return core::length(core::Vec3{to_world.m[c][0], to_world.m[c][1], to_world.m[c][2]});
    };
    const float scale = model.lods().empty() ? 1.0f : std::max(column(0), std::max(column(1), column(2)));
    return chooseLodScaled(model, scale, center, radius, camera_position, pixels_per_unit, pixel_limit, current, shape);
}

std::uint32_t VulkanRenderer::chooseLodScaled(const SkinnedModel& model, float scale, const core::Vec3& center,
                                              float radius, const core::Vec3& camera_position, float pixels_per_unit,
                                              float pixel_limit, std::uint32_t current, BoxShape shape) const {
    if (psxLimited(model)) return model.limitedLod();  // a cualquier distancia, como en aquella consola
    if (!post_.lods || model.lods().empty()) {
        return 0;
    }
    // (conservador: con la camara dentro, LOD0)
    const float distance = nearestDistance(center, radius, shape, camera_position);
    if (distance <= 0.01f) {
        return 0;
    }
    const float pixels = scale * pixels_per_unit / distance;
    const float limit = std::max(pixel_limit > 0.0f ? pixel_limit : post_.lod_pixel_error, 0.05f);
    const auto& lods = model.lods();
    // El mas simple cuyo error proyectado no pasa de `allowed` pixeles.
    const auto simplest = [&](float allowed) -> std::uint32_t {
        for (std::size_t level = lods.size(); level > 0; --level) {
            if (lods[level - 1].error * pixels <= allowed) {
                return static_cast<std::uint32_t>(level);
            }
        }
        return 0;
    };
    const std::uint32_t wanted = simplest(limit);
    // Histeresis (kLodHysteresis): con mas detalle del que hace falta se
    // sigue en el nivel actual hasta que el siguiente entra con margen; con
    // menos (su error ya pasa del permitido), al nivel que toca ya mismo.
    if (current > lods.size() || current >= wanted) return wanted;
    return std::max(current, simplest(limit * kLodHysteresis));
}

template <typename Draw>
std::uint32_t VulkanRenderer::forEachVisibleSubmesh(const ActorDraw& actor,
                                                    const core::Frustum& frustum,
                                                    Draw&& draw) const {
    const SkinnedModel& model = skinned_models_[actor.model];
    // Rigidos: el LOD elegido (actor.lod, 0 en los animados).
    const auto& submeshes = model.lodSubmeshes(actor.lod);

    if (!actor.per_submesh) {
        // Animado: la esfera del actor, como caja.
        const Vec3 r{actor.bounds_radius, actor.bounds_radius, actor.bounds_radius};
        if (!frustum.intersects(core::Aabb{actor.bounds_center - r, actor.bounds_center + r})) {
            return 0;
        }
    } else if (!frustum.intersects(actor.world_box)) {
        // Escenario: la caja de todas sus submallas primero (la mayoria de los
        // objetos quedan fuera de cada cascada o cara de una luz).
        return 0;
    }

    std::uint32_t drawn = 0;
    for (std::uint32_t i = 0; i < submeshes.size(); ++i) {
        if (model.materials()[submeshes[i].material].transparent) {
            continue;  // Vidrio y agua: un diferido no puede mezclarlos.
        }
        // (Sin caja propia, p. ej. LOD0 de un actor que la camara ve con otro
        // LOD: basta con world_box, ya probada arriba.)
        if (const core::Aabb* box = submeshBox(actor, i); box != nullptr && !frustum.intersects(*box)) {
            continue;
        }
        draw(i);
        ++drawn;
    }
    return drawn;
}

// Error de LOD (en texeles del mapa) que se permite en las sombras de las
// luces locales. Por debajo del desplazamiento por normal del shader (0.5 a 2
// texeles), para que la malla simplificada no tape a la real.
constexpr float kLocalShadowLodTexels = 0.5f;
constexpr float kCascadeShadowLodTexels = 0.5f;

std::uint32_t VulkanRenderer::shadowLod(const SkinnedModel& model, float max_scale, float allowed) const {
    if (psxLimited(model)) return model.limitedLod();
    if (!post_.lods) return 0;
    const auto& lods = model.lods();
    for (std::size_t level = lods.size(); level > 0; --level) {
        if (lods[level - 1].error * max_scale <= allowed) return static_cast<std::uint32_t>(level);
    }
    return 0;
}

VulkanRenderer::ActorShadowJob VulkanRenderer::prepareActorShadows(std::uint32_t frame_index,
                                                                   const core::Mat4& light_view_projection,
                                                                   const Vec3& light_position, float range,
                                                                   float texel_world_size, ShadowActors which,
                                                                   std::uint32_t layer_mask) {
    ActorShadowJob job;
    job.frame_index = frame_index;
    job.light_view_projection = light_view_projection;
    job.light_position = light_position;
    job.range = range;
    job.texel_world_size = texel_world_size;
    job.which = which;
    job.layer_mask = layer_mask;
    // Luces locales: solo los actores de las celdas que alcanza (rejilla), no
    // todos (cada cara de cada luz los recorria enteros).
    // Mapas del sol (v42): solo los que pueden dejar sombra (shadowCasters).
    const bool local = range > 0.0f;
    job.casters = local ? &actorsNear(light_position, range) : &shadowCasters(texel_world_size, which, layer_mask);
    // Y detras, la sombra del arma en primera persona (RM2-capas): sus copias
    // con el transform real (no estan en la rejilla de las luces locales). Solo
    // en las sombras de las luces (cascadas del sol y luces locales): el mapa
    // de la lluvia y el del cielo (shadow_cascade_drawing_ = -1) no la llevan.
    const bool light_shadow = local || shadow_cascade_drawing_ >= 0;
    job.candidates = job.casters->size() + (light_shadow ? viewmodel_shadow_draws_.size() : 0u);
    if (shadow_pieces_.empty()) shadow_pieces_.resize(1);
    return job;
}

void VulkanRenderer::recordActorShadows(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                        const core::Mat4& light_view_projection, const Vec3& light_position, float range,
                                        float texel_world_size, ShadowActors which, std::uint32_t layer_mask) {
    const ActorShadowJob job = prepareActorShadows(frame_index, light_view_projection, light_position, range,
                                                   texel_world_size, which, layer_mask);
    recordActorShadowRange(cmd, job, 0, job.candidates, shadow_pieces_[0]);
    finishActorShadows(cmd, job, 1);
}

void VulkanRenderer::finishActorShadows(const vk::raii::CommandBuffer& cmd, const ActorShadowJob& job, std::size_t pieces) {
    virtual_shadow_scratch_.clear();
    for (std::size_t p = 0; p < pieces; ++p) {
        const ActorShadowPiece& piece = shadow_pieces_[p];
        shadow_draw_calls_ += piece.draw_calls;
        shadow_submeshes_ += piece.submeshes;
        if (piece.surface && !isolated()) surface_shadow_frame_ = frame_count_;
        virtual_shadow_scratch_.insert(virtual_shadow_scratch_.end(), piece.virtual_draws.begin(), piece.virtual_draws.end());
    }
    recordVirtualShadows(cmd, job.light_view_projection, job.texel_world_size);
}

void VulkanRenderer::beginSunMap(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const vk::RenderingInfo& info,
                                 const vk::Viewport& viewport, const vk::Rect2D& scissor, int cascade,
                                 const core::Mat4& light_view_projection, float texel_world_size, ShadowActors which) {
    const auto set_area = [&](const vk::raii::CommandBuffer& out) {
        out.setViewport(0, viewport);
        out.setScissor(0, scissor);
    };
    // Cascada que se dibuja: los actores se filtran por su tramo (animados) y por
    // su trozo de vista (sombra barrida). Se restaura despues: el mapa de lluvia y
    // las luces locales no se filtran.
    const int previous_cascade = shadow_cascade_drawing_;
    shadow_cascade_drawing_ = cascade;
    const ActorShadowJob job = prepareActorShadows(frame_index, light_view_projection, {}, 0.0f, texel_world_size, which,
                                                   sun_shadow_layers_);
    constexpr std::size_t kGrain = 96;  // actores por tramo, como poco
    const std::size_t pieces = psx() ? 1 : parallel_commands_.pieces(job.candidates, kGrain);
    if (pieces > 1) {
        if (shadow_pieces_.size() < pieces) shadow_pieces_.resize(pieces);
        ParallelCommands::Target target;
        target.depth = shadow_map_.format();
        vk::RenderingInfo part = info;
        part.flags |= vk::RenderingFlagBits::eSuspending;
        parallel_commands_.record(cmd, part, target, pieces, [&](const vk::raii::CommandBuffer& out, std::size_t piece) {
            set_area(out);
            recordActorShadowRange(out, job, ParallelCommands::firstOf(job.candidates, pieces, piece),
                                   ParallelCommands::firstOf(job.candidates, pieces, piece + 1), shadow_pieces_[piece]);
        });
        part.flags = info.flags | vk::RenderingFlagBits::eResuming;
        compat::beginRendering(cmd, part);
        set_area(cmd);
    } else {
        compat::beginRendering(cmd, info);
        set_area(cmd);
        recordActorShadowRange(cmd, job, 0, job.candidates, shadow_pieces_[0]);
    }
    finishActorShadows(cmd, job, pieces);
    shadow_cascade_drawing_ = previous_cascade;
}

// Un tramo de las sombras de actores de un mapa. Lo llaman varios hilos a la vez:
// solo lee del renderizador, y escribe en `cmd` y en `piece`.
void VulkanRenderer::recordActorShadowRange(const vk::raii::CommandBuffer& cmd, const ActorShadowJob& job, std::size_t first,
                                            std::size_t last, ActorShadowPiece& piece) {
    const std::uint32_t frame_index = job.frame_index;
    const core::Mat4& light_view_projection = job.light_view_projection;
    const Vec3& light_position = job.light_position;
    const float range = job.range;
    const float texel_world_size = job.texel_world_size;
    const ShadowActors which = job.which;
    const std::uint32_t layer_mask = job.layer_mask;
    piece.virtual_draws.clear();  // geometria virtualizada: sus dibujos, al final
    piece.draw_calls = piece.submeshes = 0;
    piece.surface = false;
    // Las cascadas se dibujan con depth clamp (range == 0): lo que queda entre
    // el sol y la cascada tambien proyecta sombra dentro, asi que no se
    // descarta por el plano cercano.
    const bool local = range > 0.0f;
    const core::Frustum frustum(light_view_projection, /*ignore_near=*/!local);

    // Dos pipelines: solo profundidad para lo opaco (casi todo) y con recorte
    // por alfa para hojas y rejas. Comparten layout, asi que al cambiar de
    // uno a otro los sets y las push constants siguen valiendo.
    const vk::Pipeline opaque_pipeline =
        local ? *skinned_pass_.localShadowPipeline(false) : *skinned_pass_.shadowPipeline(false);
    const vk::Pipeline masked_pipeline =
        local ? *skinned_pass_.localShadowPipeline(true) : *skinned_pass_.shadowPipeline(true);
    vk::Pipeline bound_pipeline{};
    // El de los meshlets (cascadas) y su set de cada modelo: se enlazan solo al
    // cambiar (antes, en cada actor: dos sets y dos pipelines por objeto).
    bool mesh_pipeline_bound = false;
    vk::DescriptorSet bound_meshlet_set{};
    // Buffers de vertices e indices: solo al cambiar de modelo.
    std::uint32_t bound_buffers_model = UINT32_MAX;
    const VulkanBuffer* bound_indices = nullptr;
    const auto bind = [&](vk::Pipeline pipeline) {
        if (bound_pipeline == pipeline) {
            return;
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
        if (!bound_pipeline) {
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.shadowLayout(),
                                   0, *skin_sets_[frame_index], nullptr);
        }
        bound_pipeline = pipeline;
        mesh_pipeline_bound = false;
    };

    std::vector<std::uint32_t>& visible = piece.visible;
    const std::vector<std::uint32_t>& casters = *job.casters;
    const std::size_t listed = casters.size();
    for (std::size_t n = first; n < last; ++n) {
        const bool own = n < listed;  // de actor_draws_
        if (own && local) {
            // Lo mismo que abajo, sin traer su ActorDraw.
            const DrawLite& lite = draw_lites_[casters[n]];
            if ((lite.flags & kLiteCasts) == 0 || !scene::layersVisible(lite.layers, layer_mask)) continue;
            const float reach = range + lite.radius;
            const Vec3 offset = lite.center - light_position;
            if (core::dot(offset, offset) > reach * reach) continue;
        }
        const ActorDraw& draw = own ? actor_draws_[casters[n]] : viewmodel_shadow_draws_[n - listed];
        if (!draw.cast_shadows) {
            continue;  // MeshRenderer con "Proyecta sombras" apagado.
        }
        if (!scene::layersVisible(draw.layers, layer_mask)) {
            continue;  // Capas de render sin sombra de esta luz (Light.shadow_layers).
        }
        if (draw.opacity <= 0.002f) {
            continue;  // MeshRenderer.alpha = 0: ni se ve ni hace sombra.
        }
        if (which != ShadowActors::All && which != ShadowActors::Solid &&
            (which == ShadowActors::Animated) == (draw.per_submesh && !draw.mobile)) {
            continue;  // cache de las cascadas: estaticos o animados (y lo rigido que se mueve)
        }
        if (local) {
            const float reach = range + draw.bounds_radius;
            const Vec3 offset = draw.bounds_center - light_position;
            if (core::dot(offset, offset) > reach * reach) {
                continue;
            }
        } else if (!draw.per_submesh && shadow_cascade_drawing_ >= 0) {
            // Animado en una cascada del sol: solo si su sombra puede caer en
            // el tramo de profundidad que esa cascada cubre (los pixeles de
            // otras profundidades leen otra cascada). Antes iba a las cuatro:
            // un personaje junto a la camara se dibujaba cada frame tambien en
            // las que cubren 100 m. (El mapa de lluvia no filtra: -1.)
            if (!animatedShadowInCascade(draw, static_cast<std::uint32_t>(shadow_cascade_drawing_))) continue;
        }
        // Cascada del sol: su sombra (la esfera barrida en la direccion de la
        // luz hasta el fondo de la caja de la cascada) no toca el trozo de
        // vista de esta cascada: lo que hay detras de la camara o muy a un
        // lado no deja nada que se vea. Antes se dibujaba todo lo que cayera
        // en la caja de la cascada (una esfera alrededor del trozo).
        const core::Frustum* slice =
            !local && shadow_slices_valid_ && shadow_cascade_drawing_ >= 0 &&
                    shadow_cascade_drawing_ < static_cast<int>(scene::kShadowCascadeCount)
                ? &shadow_slice_frustums_[static_cast<std::uint32_t>(shadow_cascade_drawing_)]
                : nullptr;
        const std::uint32_t slice_index = slice != nullptr ? static_cast<std::uint32_t>(shadow_cascade_drawing_) : 0u;
        // Lo que alcanza su sombra segun lo alto que es, este donde este (fuera
        // de pantalla, a la espalda). Antes se barria un alcance fijo (76 m en
        // la cascada cercana): una torre o un titan mas lejos hacia el sol no
        // hacian sombra junto a la camara.
        const float slice_reach =
            slice != nullptr ? shadowSweep(slice_index, draw.bounds_center.y + draw.bounds_radius) : 0.0f;
        const float slice_pad = slice != nullptr ? shadow_slice_pad_[slice_index] : 0.0f;
        if (slice != nullptr && !own &&  // (los demas ya lo pasaron: shadowCasters)
            !slice->intersectsSwept(draw.bounds_center, draw.bounds_center + shadow_light_travel_ * slice_reach,
                                    draw.bounds_radius + slice_pad)) {
            continue;
        }

        const SkinnedModel& model = skinned_models_[draw.model];

        // Cascadas: el detalle lo decide el texel, no la camara. Un objeto
        // de menos de medio texel no deja una sombra que se vea, y el LOD
        // puede desviarse hasta lo que mide un texel (el mapa no ve mas).
        std::uint32_t lod = draw.lod;
        if (local && draw.per_submesh) {
            // Luces locales: el detalle lo decide la distancia a la luz, no a
            // la camara (con la de la camara la silueta cambiaba al andar y la
            // sombra temblaba). El error permitido es medio texel del mapa de
            // ESA luz en su parte mas cercana: antes era un tope fijo (2/1024
            // por metro) que en un foco de 2048 o de cono estrecho eran varios
            // texeles, mas que el sesgo del shader, y la malla simplificada
            // asomaba por encima de la real: el objeto se sombreaba a si mismo
            // a manchas (ruido).
            //
            // NO depende del LOD de la camara: con el, cada vez que un objeto
            // cambiaba de LOD al moverse la camara su sombra cambiaba de forma
            // o desaparecia (parpadeo). Que la camara vea una malla mas simple
            // que la del mapa lo compensa el shader (lod_error_per_meter_).
            const float distance = std::max(core::length(draw.bounds_center - light_position) - draw.bounds_radius, 0.05f);
            lod = shadowLod(model, draw.max_scale, distance * texel_world_size * kLocalShadowLodTexels);
        } else if (!local && !draw.per_submesh) {
            // Animado en una cascada del sol: su LOD de sombra (ActorDraw::
            // shadow_lod, con el error de siempre; la vista usa uno mas fino).
            lod = draw.shadow_lod;
        } else if (texel_world_size > 0.0f && draw.per_submesh) {
            // (En los niveles lejanos, texel y medio: lo menudo es ruido.)
            const float min_texels = shadow_cascade_drawing_ >= static_cast<int>(scene::kShadowCascadeCount)
                                         ? std::max(budget_.shadowMinTexels(), 1.5f)
                                         : budget_.shadowMinTexels();
            if (draw.bounds_radius < texel_world_size * min_texels) {
                continue;
            }
            // Como mucho medio texel, sin depender del presupuesto: al bajar
            // el detalle con muchos objetos la malla de la sombra asomaba
            // varios texeles por encima de la real y el objeto se sombreaba a
            // si mismo (y parpadeaba cada vez que el presupuesto cambiaba de
            // nivel). El shader cubre ese medio texel.
            lod = shadowLod(model, draw.max_scale, texel_world_size * kCascadeShadowLodTexels);
        }

        // Submallas que tocan el volumen de la luz (una sola prueba).
        visible.clear();
        // Cascada del sol: cada cluster de un escenario tambien pasa la prueba
        // de la sombra barrida (un escenario grande, como el lote estatico de
        // una ciudad, es un solo actor cuya esfera lo toca todo).
        const auto keep_cluster = [&](const core::Aabb& box) {
            if (slice == nullptr || !draw.per_submesh) return true;
            const Vec3 center = (box.min + box.max) * 0.5f;
            const float radius = core::length(box.max - box.min) * 0.5f;
            const float reach = shadowSweep(slice_index, box.max.y);
            return slice->intersectsSwept(center, center + shadow_light_travel_ * reach, radius + slice_pad);
        };
        // Geometria virtualizada (recordVirtualShadows): lo opaco, cluster a cluster con
        // el error de este mapa. Aqui queda lo demas del modelo.
        const bool virtual_shadow = own && !local && texel_world_size > 0.0f && draw.virtual_shadow;
        if (virtual_shadow) {
            if (frustum.intersects(draw.world_box) && keep_cluster(draw.world_box)) {
                piece.virtual_draws.push_back(casters[n]);
            }
            if (virtual_models_[draw.model].all) continue;
        }
        if (lod == draw.lod) {
            piece.submeshes += forEachVisibleSubmesh(draw, frustum, [&](std::uint32_t i) {
                const core::Aabb* box = submeshBox(draw, i);
                if (!keep_cluster(box != nullptr ? *box : draw.world_box)) return;
                visible.push_back(i);
            });
        } else if (lod == 0) {
            ActorDraw full = draw;
            full.lod = 0;
            piece.submeshes += forEachVisibleSubmesh(full, frustum, [&](std::uint32_t i) {
                if (!keep_cluster(lod0Box(draw, i))) return;
                visible.push_back(i);
            });
        } else {
            // Otro LOD que el de la camara: sin cajas por cluster, la caja de
            // todo el actor (mas ajustada que su esfera; los LODs lejanos
            // tienen pocos clusteres).
            const Vec3 r{draw.bounds_radius, draw.bounds_radius, draw.bounds_radius};
            const core::Aabb whole = draw.per_submesh && !model.submeshes().empty()
                                         ? draw.world_box
                                         : core::Aabb{draw.bounds_center - r, draw.bounds_center + r};
            if (frustum.intersects(whole) && keep_cluster(whole)) {
                const auto& submeshes = model.lodSubmeshes(lod);
                for (std::uint32_t i = 0; i < submeshes.size(); ++i) {
                    if (!model.materials()[submeshes[i].material].transparent) visible.push_back(i);
                }
                piece.submeshes += static_cast<std::uint32_t>(visible.size());
            }
        }
        if (virtual_shadow) {
            const std::vector<asset::SubMesh>& submeshes = model.lodSubmeshes(lod);
            std::erase_if(visible, [&](std::uint32_t i) { return virtualMaterialOf(draw.model, submeshes[i].material); });
        }
        if (visible.empty()) {
            continue;
        }

        const core::Mat4 light_model_view_projection = light_view_projection * draw.transform;

        // --- Mesh shaders: lo opaco de los escenarios en las cascadas ---
        // Por meshlets (shadow_meshlet.task/.mesh): la GPU descarta los que
        // caen fuera de la cascada y, en mallas cerradas, los que miran en
        // contra de la luz. Lo recortado por alfa sigue por el pipeline de
        // siempre (necesita la textura).
        bool meshlet_opaque = false;
        // Con opacidad por instancia < 1 todo va por el pipeline con recorte
        // (el tramado de skinned_shadow.frag): sin meshlets.
        if (!local && texel_world_size > 0.0f && draw.per_submesh && !draw.dissolve && skinned_pass_.meshShadersEnabled() &&
            model.hasMeshlets() && lod < model.lodCount()) {  // (el recortado no tiene meshlets)
            meshlet_opaque = true;
            const auto& ranges = model.meshletRanges(lod);
            const auto& lod_submeshes = model.lodSubmeshes(lod);
            // Direccion de los rayos en el espacio del modelo (la inversa de
            // un giro es su traspuesta). Con escala no uniforme los conos no
            // valen: sin descarte por cono.
            const Vec3 travel = -ibl_to_light_;
            const core::Mat4& t = draw.transform;
            Vec3 columns[3];
            float scales[3];
            for (int c = 0; c < 3; ++c) {
                columns[c] = Vec3{t.m[c][0], t.m[c][1], t.m[c][2]};
                scales[c] = core::length(columns[c]);
            }
            const bool uniform = std::abs(scales[0] - scales[1]) < scales[0] * 0.01f &&
                                 std::abs(scales[0] - scales[2]) < scales[0] * 0.01f && scales[0] > 1e-6f;
            const Vec3 local_travel = core::normalize(
                Vec3{core::dot(columns[0], travel), core::dot(columns[1], travel), core::dot(columns[2], travel)});
            GpuMeshletShadowPush mesh_push{};
            mesh_push.light_model_view_projection = light_model_view_projection;
            mesh_push.bone_offset = draw.bone_offset;
            // Meshlets de espaldas a la luz en mallas cerradas: fuera (la cara
            // que mira a la luz ya deja la misma profundidad, la sombra es la
            // misma por las dos caras). Quitarlo costaba ~30 ms de cascadas
            // con el sol rasante en Horizonz (2 ms con el descarte).
            // CRAMION_SHADOW_CONE_CULL=0 lo apaga (comparar).
            static const bool cone_cull = [] {
                const char* v = std::getenv("CRAMION_SHADOW_CONE_CULL");
                return v == nullptr || v[0] != '0';
            }();
            mesh_push.flags = cone_cull && model.closed(lod) && uniform ? 1u : 0u;
            mesh_push.light_direction = toVec4(local_travel, 0.0f);

            std::uint32_t run_first = 0;
            std::uint32_t run_count = 0;
            const auto flush_meshlets = [&]() {
                if (run_count == 0) return;
                if (!mesh_pipeline_bound) {
                    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *skinned_pass_.meshShadowPipeline());
                    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.meshShadowLayout(), 0,
                                           *skin_sets_[frame_index], nullptr);
                    mesh_pipeline_bound = true;
                    bound_meshlet_set = vk::DescriptorSet{};
                    bound_pipeline = vk::Pipeline{};  // el pipeline de siempre vuelve a enlazar sus sets
                }
                if (bound_meshlet_set != *model.meshletSet()) {
                    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.meshShadowLayout(), 1,
                                           *model.meshletSet(), nullptr);
                    bound_meshlet_set = *model.meshletSet();
                }
                mesh_push.first_meshlet = run_first;
                mesh_push.meshlet_count = run_count;
                cmd.pushConstants<GpuMeshletShadowPush>(
                    *skinned_pass_.meshShadowLayout(),
                    vk::ShaderStageFlagBits::eTaskEXT | vk::ShaderStageFlagBits::eMeshEXT, 0, mesh_push);
                cmd.drawMeshTasksEXT((run_count + 31) / 32, 1, 1);
                ++piece.draw_calls;
                run_count = 0;
            };
            for (const std::uint32_t i : visible) {
                const SkinnedModel::Material& material = model.materials()[lod_submeshes[i].material];
                if (material.alpha_masked || material.transparent || ranges[i].count == 0 ||
                    tessellatedMaterial(material) || surfaceShadowPipeline(material, local)) {
                    continue;  // recortado, teselado o con vertex(): por su pipeline
                }
                if (run_count > 0 && run_first + run_count == ranges[i].first) {
                    run_count += ranges[i].count;
                } else {
                    flush_meshlets();
                    run_first = ranges[i].first;
                    run_count = ranges[i].count;
                }
            }
            flush_meshlets();
            // Si los meshlets ya dibujaron todo (nada recortado ni teselado),
            // el pipeline de siempre no tiene nada que hacer con este actor.
            bool raster_left = false;
            for (const std::uint32_t i : visible) {
                const SkinnedModel::Material& material = model.materials()[lod_submeshes[i].material];
                raster_left = raster_left || material.alpha_masked || tessellatedMaterial(material) ||
                              surfaceShadowPipeline(material, local);
            }
            if (!raster_left) continue;
        }

        bind(bound_pipeline ? bound_pipeline : opaque_pipeline);

        GpuSkinnedShadowPush push{};
        push.light_model_view_projection = light_model_view_projection;
        push.bone_offset = draw.bone_offset;
        // Opacidad por instancia < 1: lo opaco tambien va por el pipeline con
        // recorte (sin alfa de textura) y skinned_shadow.frag lo disuelve.
        push.opacity = draw.opacity;
        cmd.pushConstants<GpuSkinnedShadowPush>(*skinned_pass_.shadowLayout(), skinned_pass_.shadowPushStages(), 0,
                                                push);

        if (draw.model != bound_buffers_model || draw.morph != UINT32_MAX || &model.indices(lod) != bound_indices) {
            bindActorVertices(cmd, frame_index, draw, model);  // (con formas: los suyos deformados)
            bound_indices = &model.indices(lod);
            cmd.bindIndexBuffer(*bound_indices->handle(), 0, vk::IndexType::eUint32);
            bound_buffers_model = draw.morph != UINT32_MAX ? UINT32_MAX : draw.model;
        }

        // Primero todo lo opaco con el pipeline de solo profundidad (sin
        // material: no lee texturas). Luego lo recortado por alfa: la textura
        // del material decide (las hojas proyectan la sombra de las hojas, no
        // la de su rectangulo); el material se vincula solo al cambiar.
        //
        // Batching: la sombra opaca no depende del material, asi que las
        // submallas visibles que estan seguidas en el buffer de indices (los
        // clusteres de un escenario lo estan casi siempre) van en UNA llamada.
        // Las recortadas solo se juntan si comparten material.
        for (int masked = 0; masked < 2; ++masked) {
            if (masked == 0 && meshlet_opaque) continue;  // ya lo dibujaron los meshlets
            bool pipeline_set = false;
            std::uint32_t bound_material = UINT32_MAX;
            std::uint32_t run_first = 0;
            std::uint32_t run_count = 0;
            const auto flush = [&]() {
                if (run_count == 0) return;
                cmd.drawIndexed(run_count, 1, run_first, 0, 0);
                ++piece.draw_calls;
                run_count = 0;
            };
            for (const std::uint32_t i : visible) {
                const asset::SubMesh& submesh = model.lodSubmeshes(lod)[i];
                if ((model.materials()[submesh.material].alpha_masked || draw.dissolve) != (masked != 0) ||
                    tessellatedMaterial(model.materials()[submesh.material]) ||
                    surfaceShadowPipeline(model.materials()[submesh.material], local)) {
                    continue;  // los teselados y los de vertex() van despues, con su pipeline
                }
                if (!pipeline_set) {
                    bind(masked != 0 ? masked_pipeline : opaque_pipeline);
                    pipeline_set = true;
                }
                if (masked != 0 && submesh.material != bound_material) {
                    flush();
                    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
                                           *skinned_pass_.shadowLayout(), 1,
                                           *model.materialSet(submesh.material), nullptr);
                    bound_material = submesh.material;
                    // El recorte usa textura x alfa del color base (como el
                    // pase principal). Lo opaco que solo esta aqui por la
                    // opacidad de la instancia, sin recorte (-1).
                    push.alpha_factor = model.materials()[submesh.material].alpha_masked
                                            ? model.materials()[submesh.material].base_color.w
                                            : -1.0f;
                    cmd.pushConstants<GpuSkinnedShadowPush>(*skinned_pass_.shadowLayout(),
                                                            skinned_pass_.shadowPushStages(), 0, push);
                }
                if (run_count > 0 && run_first + run_count == submesh.first_index) {
                    run_count += submesh.index_count;  // sigue al anterior: se alarga
                } else {
                    flush();
                    run_first = submesh.first_index;
                    run_count = submesh.index_count;
                }
            }
            flush();
        }

        // --- Relieve teselado: la sombra sube con los vertices ---
        // Cada submalla con su material (la altura sale de su textura). La
        // camara va al espacio del modelo para partir como lo que ella ve.
        bool tess_push_ready = false;
        for (const std::uint32_t i : visible) {
            const asset::SubMesh& submesh = model.lodSubmeshes(lod)[i];
            const SkinnedModel::Material& material = model.materials()[submesh.material];
            if (!tessellatedMaterial(material) || surfaceShadowPipeline(material, local)) continue;
            bind(*skinned_pass_.shadowTessPipeline(local, material.alpha_masked || draw.dissolve));
            if (!tess_push_ready) {
                const core::Mat4& t = draw.transform;
                const core::Vec4 camera_model = core::inverse(t) * toVec4(camera_position_, 1.0f);
                push.camera_model = core::Vec4{camera_model.x, camera_model.y, camera_model.z, 0.0f};
                push.model_scale = core::Vec4{core::length(Vec3{t.m[0][0], t.m[0][1], t.m[0][2]}),
                                              core::length(Vec3{t.m[1][0], t.m[1][1], t.m[1][2]}),
                                              core::length(Vec3{t.m[2][0], t.m[2][1], t.m[2][2]}), 0.0f};
                tess_push_ready = true;
            }
            push.height = material.emissive.w;
            push.max_factor = static_cast<float>((material.shader_flags & GpuSkinnedPush::kTessFactorMask) >>
                                                 GpuSkinnedPush::kTessFactorShift);
            push.alpha_factor = material.alpha_masked ? material.base_color.w : -1.0f;
            cmd.pushConstants<GpuSkinnedShadowPush>(*skinned_pass_.shadowLayout(), skinned_pass_.shadowPushStages(),
                                                    0, push);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.shadowLayout(), 1,
                                   *model.materialSet(submesh.material), nullptr);
            cmd.drawIndexed(submesh.index_count, 1, submesh.first_index, 0, 0);
            ++piece.draw_calls;
        }

        // --- .crshader con vertex(): la sombra se mueve con los vertices ---
        // surface_shadow.vert con el codigo del usuario: la luz y el modelo
        // por separado (vertex() trabaja en el mundo) y sus propiedades.
        bool surface_push_ready = false;
        GpuSurfaceShadowPush surface_push{};
        for (const std::uint32_t i : visible) {
            const asset::SubMesh& submesh = model.lodSubmeshes(lod)[i];
            const SkinnedModel::Material& material = model.materials()[submesh.material];
            const vk::Pipeline pipeline = surfaceShadowPipeline(material, local);
            if (!pipeline) continue;
            bind(pipeline);
            if (!surface_push_ready) {
                const core::Mat4& t = draw.transform;
                surface_push.light_view_projection = light_view_projection;
                surface_push.bone_offset = draw.bone_offset;
                for (int r = 0; r < 3; ++r) {
                    surface_push.model_rows[r] = core::Vec4{t.m[0][r], t.m[1][r], t.m[2][r], t.m[3][r]};
                }
                surface_push_ready = true;
            }
            surface_push.alpha_factor = material.base_color.w;
            surface_push.flags = (material.alpha_masked ? GpuSurfaceShadowPush::kAlphaTested : 0u) |
                                 (static_cast<std::uint32_t>(std::lround(draw.opacity * 255.0f))
                                  << GpuSurfaceShadowPush::kOpacityShift);
            // VERTEX_COLOR en el vertex() de la sombra (como en surface.vert).
            if ((material.shader_flags & GpuSkinnedPush::kFlagVertexColor) != 0u) {
                surface_push.flags |= GpuSurfaceShadowPush::kVertexColor;
            }
            surface_push.pick_id = pushSurfaceParams(frame_index, material.surface_params);
            cmd.pushConstants<GpuSurfaceShadowPush>(*skinned_pass_.shadowLayout(), skinned_pass_.shadowPushStages(), 0,
                                                    surface_push);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.shadowLayout(), 1,
                                   *model.materialSet(submesh.material), nullptr);
            cmd.drawIndexed(submesh.index_count, 1, submesh.first_index, 0, 0);
            ++piece.draw_calls;
            piece.surface = true;
        }
    }
}

void VulkanRenderer::bindPlantShadow(std::uint32_t frame_index) {
    const std::uint32_t revision = terrain_pass_.plantShadowRevision();
    if (frame_index >= kMaxFramesInFlight || plant_shadow_bound_[frame_index] == revision) return;
    plant_shadow_bound_[frame_index] = revision;
    const vk::ImageView map = terrain_pass_.plantShadowView();
    if (!map) return;  // modo compatible
    if (lighting_pass_.hasBinding(32) && frame_index < lighting_sets_.size()) {
        const vk::DescriptorImageInfo info{terrain_pass_.plantShadowSampler(), map, compat::depthReadOnlyLayout()};
        vk::WriteDescriptorSet write{};
        write.dstSet = *lighting_sets_[frame_index];
        write.dstBinding = 32;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(info);
        device_.handle().updateDescriptorSets(write, nullptr);
    }
    if (device_.rayTracingSupported()) {
        ray_tracing_.setPlantShadow(device_, frame_index, terrain_pass_.plantShadowSampler(), map);
    }
}

void VulkanRenderer::updateLightingDescriptors() {
    // Se rehace cada vez que cambia el G-buffer (al redimensionar la ventana).

    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        vk::DescriptorBufferInfo camera_info{};
        camera_info.buffer = *camera_buffers_[i].handle();
        camera_info.range = sizeof(GpuCamera);

        vk::DescriptorBufferInfo lights_info{};
        lights_info.buffer = *light_buffers_[i].handle();
        lights_info.range = sizeof(GpuLights);

        vk::DescriptorBufferInfo shadows_info{};
        shadows_info.buffer = *shadow_buffers_[i].handle();
        shadows_info.range = sizeof(GpuShadows);

        vk::DescriptorImageInfo shadow_map_info{};
        shadow_map_info.sampler = *shadow_map_.sampler();
        shadow_map_info.imageView = *shadow_map_.image().view();
        shadow_map_info.imageLayout = compat::depthReadOnlyLayout();

        // Las sombras locales reutilizan el muestreador de comparacion de las
        // cascadas: mismo filtrado y mismo borde "iluminado".
        vk::DescriptorImageInfo spot_shadow_info{};
        spot_shadow_info.sampler = *shadow_map_.sampler();
        spot_shadow_info.imageView = *local_shadow_maps_.spotImage().view();
        spot_shadow_info.imageLayout = compat::depthReadOnlyLayout();

        vk::DescriptorImageInfo point_shadow_info{};
        point_shadow_info.sampler = *shadow_map_.sampler();
        point_shadow_info.imageView = *local_shadow_maps_.pointImage().view();
        point_shadow_info.imageLayout = compat::depthReadOnlyLayout();

        vk::DescriptorBufferInfo local_shadows_info{};
        local_shadows_info.buffer = *local_shadow_buffers_[i].handle();
        local_shadows_info.range = sizeof(GpuLocalShadows);

        // Bindings 1 y 2: albedo y normales. Binding 3: la profundidad, que se
        // lee en su propio layout de solo lectura. (El material va aparte, en
        // el binding 12.)
        std::array<vk::DescriptorImageInfo, 3> image_infos{};
        const std::array<const VulkanImage*, 2> surface = {&gbuffer_.albedo(), &gbuffer_.normal()};
        for (std::size_t attachment = 0; attachment < surface.size(); ++attachment) {
            image_infos[attachment].sampler = *lighting_pass_.sampler();
            image_infos[attachment].imageView = *surface[attachment]->view();
            image_infos[attachment].imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        }

        image_infos[2].sampler = *lighting_pass_.sampler();
        image_infos[2].imageView = *gbuffer_.depth().view();
        image_infos[2].imageLayout = compat::depthReadOnlyLayout();

        vk::DescriptorImageInfo material_info{};
        material_info.sampler = *lighting_pass_.sampler();
        material_info.imageView = *gbuffer_.material().view();
        material_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

        vk::DescriptorImageInfo environment_info{};
        environment_info.sampler = *ibl_probe_.sampler();
        environment_info.imageView = *ibl_probe_.environmentView();
        environment_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

        vk::DescriptorImageInfo brdf_info{};
        brdf_info.sampler = *ibl_probe_.sampler();
        brdf_info.imageView = *ibl_probe_.brdfLutView();
        brdf_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

        vk::DescriptorBufferInfo irradiance_info{};
        irradiance_info.buffer = *ibl_probe_.irradianceBuffer().handle();
        irradiance_info.range = VK_WHOLE_SIZE;

        vk::DescriptorImageInfo ssao_info{};
        ssao_info.sampler = *lighting_pass_.sampler();
        ssao_info.imageView = *ssao_image_.view();
        ssao_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

        vk::DescriptorImageInfo sky_info{};
        sky_info.sampler = *lighting_pass_.sampler();
        sky_info.imageView = *sky_lut_.view();
        sky_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

        vk::DescriptorImageInfo gi_info{};
        gi_info.sampler = *lighting_pass_.sampler();
        gi_info.imageView = *gi_image_.view();
        gi_info.imageLayout = vk::ImageLayout::eGeneral;  // la escribe un compute

        vk::DescriptorImageInfo ssr_info{};
        ssr_info.sampler = *lighting_pass_.sampler();
        ssr_info.imageView = *ssr_image_.view();
        ssr_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

        std::array<vk::DescriptorImageInfo, ReflectionProbe::kCubeCount> probe_infos{};
        for (std::uint32_t cube = 0; cube < ReflectionProbe::kCubeCount; ++cube) {
            probe_infos[cube].sampler = *reflection_probe_.sampler();
            probe_infos[cube].imageView = *reflection_probe_.view(cube);
            probe_infos[cube].imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        }

        vk::DescriptorImageInfo clouds_info{};
        clouds_info.sampler = *lighting_pass_.sampler();
        clouds_info.imageView = *clouds_.result().view();
        clouds_info.imageLayout = VolumetricClouds::kLayout;

        // Sin HDR, la LUT del cielo ocupa su hueco (el shader no lo lee).
        vk::DescriptorImageInfo environment_hdr_info = sky_info;
        if (environment_.loaded()) {
            environment_hdr_info.sampler = *environment_.sampler();
            environment_hdr_info.imageView = *environment_.view();
        }

        std::array<vk::WriteDescriptorSet, 32> writes{};

        writes[0].dstSet = *lighting_sets_[i];
        writes[0].dstBinding = 0;
        writes[0].descriptorType = vk::DescriptorType::eUniformBuffer;
        writes[0].setBufferInfo(camera_info);

        for (std::uint32_t attachment = 0; attachment < 3; ++attachment) {
            writes[1 + attachment].dstSet = *lighting_sets_[i];
            writes[1 + attachment].dstBinding = 1 + attachment;
            writes[1 + attachment].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            writes[1 + attachment].setImageInfo(image_infos[attachment]);
        }

        writes[4].dstSet = *lighting_sets_[i];
        writes[4].dstBinding = 4;
        writes[4].descriptorType = vk::DescriptorType::eUniformBuffer;
        writes[4].setBufferInfo(lights_info);

        writes[5].dstSet = *lighting_sets_[i];
        writes[5].dstBinding = 5;
        writes[5].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[5].setImageInfo(shadow_map_info);

        writes[6].dstSet = *lighting_sets_[i];
        writes[6].dstBinding = 6;
        writes[6].descriptorType = vk::DescriptorType::eUniformBuffer;
        writes[6].setBufferInfo(shadows_info);

        writes[7].dstSet = *lighting_sets_[i];
        writes[7].dstBinding = 7;
        writes[7].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[7].setImageInfo(spot_shadow_info);

        writes[8].dstSet = *lighting_sets_[i];
        writes[8].dstBinding = 8;
        writes[8].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[8].setImageInfo(point_shadow_info);

        writes[9].dstSet = *lighting_sets_[i];
        writes[9].dstBinding = 9;
        writes[9].descriptorType = vk::DescriptorType::eUniformBuffer;
        writes[9].setBufferInfo(local_shadows_info);

        writes[10].dstSet = *lighting_sets_[i];
        writes[10].dstBinding = 10;
        writes[10].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[10].setImageInfo(ssao_info);

        writes[11].dstSet = *lighting_sets_[i];
        writes[11].dstBinding = 11;
        writes[11].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[11].setImageInfo(sky_info);

        writes[12].dstSet = *lighting_sets_[i];
        writes[12].dstBinding = 12;
        writes[12].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[12].setImageInfo(material_info);

        writes[13].dstSet = *lighting_sets_[i];
        writes[13].dstBinding = 13;
        writes[13].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[13].setImageInfo(environment_info);

        writes[14].dstSet = *lighting_sets_[i];
        writes[14].dstBinding = 14;
        writes[14].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[14].setImageInfo(brdf_info);

        writes[15].dstSet = *lighting_sets_[i];
        writes[15].dstBinding = 15;
        writes[15].descriptorType = vk::DescriptorType::eStorageBuffer;
        writes[15].setBufferInfo(irradiance_info);

        writes[16].dstSet = *lighting_sets_[i];
        writes[16].dstBinding = 16;
        writes[16].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[16].setImageInfo(gi_info);

        writes[17].dstSet = *lighting_sets_[i];
        writes[17].dstBinding = 17;
        writes[17].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[17].setImageInfo(ssr_info);

        for (std::uint32_t cube = 0; cube < ReflectionProbe::kCubeCount; ++cube) {
            vk::WriteDescriptorSet& write = writes[18 + cube];
            write.dstSet = *lighting_sets_[i];
            write.dstBinding = 18 + cube;
            write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
            write.setImageInfo(probe_infos[cube]);
        }

        writes[20].dstSet = *lighting_sets_[i];
        writes[20].dstBinding = 20;
        writes[20].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[20].setImageInfo(clouds_info);

        writes[21].dstSet = *lighting_sets_[i];
        writes[21].dstBinding = 21;
        writes[21].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[21].setImageInfo(environment_hdr_info);

        // El volumen del aire (en el modo compatible no existe el binding).
        vk::DescriptorImageInfo volumetric_info{};
        volumetric_info.sampler = *air_volume_.sampler();
        volumetric_info.imageView = *air_volume_.view();
        volumetric_info.imageLayout = vk::ImageLayout::eGeneral;
        writes[22].dstSet = *lighting_sets_[i];
        writes[22].dstBinding = 22;
        writes[22].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[22].setImageInfo(volumetric_info);

        vk::DescriptorImageInfo cloud_shadow_info{};
        cloud_shadow_info.sampler = *lighting_pass_.sampler();
        cloud_shadow_info.imageView = *clouds_.shadow().view();
        cloud_shadow_info.imageLayout = VolumetricClouds::kLayout;
        writes[23].dstSet = *lighting_sets_[i];
        writes[23].dstBinding = 23;
        writes[23].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[23].setImageInfo(cloud_shadow_info);

        vk::DescriptorImageInfo shadow_raw_info = shadow_map_info;
        shadow_raw_info.sampler = *shadow_map_.rawSampler();
        writes[24].dstSet = *lighting_sets_[i];
        writes[24].dstBinding = 24;
        writes[24].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[24].setImageInfo(shadow_raw_info);

        // Sombras por rayos, ya acumuladas en el tiempo (RGBA16UI, se lee con
        // texelFetch; vive en General: la escribe y la copia un compute).
        // (Un formato entero no admite filtro lineal: el muestreador sin
        // filtro del mapa de lluvia.)
        vk::DescriptorImageInfo rt_shadow_info{};
        rt_shadow_info.sampler = *rain_sampler_;
        rt_shadow_info.imageView = *rt_shadow_accum_.view();
        rt_shadow_info.imageLayout = vk::ImageLayout::eGeneral;
        writes[25].dstSet = *lighting_sets_[i];
        writes[25].dstBinding = 25;
        writes[25].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[25].setImageInfo(rt_shadow_info);

        // Modelo de sombreado de Disney (disney_brdf.glsl).
        vk::DescriptorImageInfo shading_info{};
        shading_info.sampler = *lighting_pass_.sampler();
        shading_info.imageView = *gbuffer_.shading().view();
        shading_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        writes[26].dstSet = *lighting_sets_[i];
        writes[26].dstBinding = 26;
        writes[26].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[26].setImageInfo(shading_info);

        // Oclusion del cielo vista desde arriba (profundidades, sin filtrar).
        vk::DescriptorImageInfo sky_terrain_info{};
        sky_terrain_info.sampler = *rain_sampler_;
        sky_terrain_info.imageView = *sky_map_terrain_.view();
        sky_terrain_info.imageLayout = compat::depthReadOnlyLayout();
        writes[27].dstSet = *lighting_sets_[i];
        writes[27].dstBinding = 27;
        writes[27].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[27].setImageInfo(sky_terrain_info);
        vk::DescriptorImageInfo sky_scene_info = sky_terrain_info;
        sky_scene_info.imageView = *sky_map_scene_.view();
        writes[28].dstSet = *lighting_sets_[i];
        writes[28].dstBinding = 28;
        writes[28].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[28].setImageInfo(sky_scene_info);

        // La sombra del sol de las plantas (en el modo compatible no hay).
        vk::DescriptorImageInfo plant_shadow_info{};
        plant_shadow_info.sampler = terrain_pass_.plantShadowSampler();
        plant_shadow_info.imageView = terrain_pass_.plantShadowView();
        plant_shadow_info.imageLayout = compat::depthReadOnlyLayout();
        writes[29].dstSet = *lighting_sets_[i];
        writes[29].dstBinding = 32;
        writes[29].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[29].setImageInfo(plant_shadow_info);

        // Pipeline PSX: su uniform (solo lo lee lighting_psx.frag).
        vk::DescriptorBufferInfo psx_info{};
        psx_info.buffer = *psx_buffers_[i].handle();
        psx_info.range = sizeof(GpuPsx);
        writes[30].dstSet = *lighting_sets_[i];
        writes[30].dstBinding = LightingPass::kPsxBinding;
        writes[30].descriptorType = vk::DescriptorType::eUniformBuffer;
        writes[30].setBufferInfo(psx_info);

        // (Los reflejos del barniz por rayos, LightingPass::kCoatBinding: writeGlassTargets.)

        // La superficie de cada texel de la GI, para ampliarla.
        vk::DescriptorImageInfo gi_guide_info{};
        gi_guide_info.sampler = *rain_sampler_;
        gi_guide_info.imageView = *gi_guide_.view();
        gi_guide_info.imageLayout = vk::ImageLayout::eGeneral;
        writes[31].dstSet = *lighting_sets_[i];
        writes[31].dstBinding = LightingPass::kGiGuideBinding;
        writes[31].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        writes[31].setImageInfo(gi_guide_info);

        // Modo compatible: el layout no tiene todos (16 texturas).
        std::vector<vk::WriteDescriptorSet> used;
        for (const vk::WriteDescriptorSet& w : writes) {
            if (lighting_pass_.hasBinding(w.dstBinding)) used.push_back(w);
        }
        device_.handle().updateDescriptorSets(used, nullptr);
    }

    // Descriptor del FXAA: la imagen ya compuesta en 8 bits.
    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        vk::DescriptorImageInfo scene_info{};
        scene_info.sampler = *post_process_pass_.sampler();
        scene_info.imageView = *ldr_color_.view();
        scene_info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

        vk::WriteDescriptorSet write{};
        write.dstSet = *post_process_sets_[i];
        write.dstBinding = 0;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(scene_info);

        device_.handle().updateDescriptorSets(write, nullptr);
    }

    writePlacedProbeDescriptors();  // sondas colocadas (binding 31)
    updateGlassDescriptors();
}

void VulkanRenderer::updateGlassDescriptors() {
    // Mismas imagenes y muestreadores que la iluminacion (se rehace con ella)
    // mas la copia de la imagen HDR sin vidrio.
    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        vk::DescriptorBufferInfo camera_info{};
        camera_info.buffer = *camera_buffers_[i].handle();
        camera_info.range = sizeof(GpuCamera);

        vk::DescriptorBufferInfo lights_info{};
        lights_info.buffer = *light_buffers_[i].handle();
        lights_info.range = sizeof(GpuLights);

        vk::DescriptorBufferInfo shadows_info{};
        shadows_info.buffer = *shadow_buffers_[i].handle();
        shadows_info.range = sizeof(GpuShadows);

        std::array<vk::DescriptorImageInfo, 7> images{};
        images[0] = vk::DescriptorImageInfo{*shadow_map_.sampler(), *shadow_map_.image().view(),
                                            compat::depthReadOnlyLayout()};
        images[1] = vk::DescriptorImageInfo{*lighting_pass_.sampler(), *gbuffer_.depth().view(),
                                            compat::depthReadOnlyLayout()};
        images[2] = vk::DescriptorImageInfo{*ssr_pyramids_.colorSampler() != vk::Sampler{} ? *ssr_pyramids_.colorSampler()
                                                                                           : *lighting_pass_.sampler(),
                                            *glass_source_.view(),
                                            vk::ImageLayout::eShaderReadOnlyOptimal};
        images[3] = vk::DescriptorImageInfo{*ibl_probe_.sampler(), *ibl_probe_.environmentView(),
                                            vk::ImageLayout::eShaderReadOnlyOptimal};
        for (std::uint32_t cube = 0; cube < 2; ++cube) {
            images[4 + cube] =
                vk::DescriptorImageInfo{*reflection_probe_.sampler(), *reflection_probe_.view(cube),
                                        vk::ImageLayout::eShaderReadOnlyOptimal};
        }
        // La luz volumetrica en 2D de antes: vacia (el agua lee el volumen del
        // aire con la niebla de lo transparente, su set 3).
        images[6] = vk::DescriptorImageInfo{*lighting_pass_.sampler(), *volumetric_image_.view(),
                                            vk::ImageLayout::eShaderReadOnlyOptimal};

        // (10 y 11, las luces por clusteres: writeLightClusterDescriptors.)
        std::array<vk::WriteDescriptorSet, SkinnedPass::kGlassClusterBinding> writes{};
        const std::array<const vk::DescriptorBufferInfo*, 3> buffers = {&camera_info, &lights_info,
                                                                        &shadows_info};
        for (std::uint32_t b = 0; b < SkinnedPass::kGlassClusterBinding; ++b) {
            writes[b].dstSet = *glass_sets_[i];
            writes[b].dstBinding = b;
            writes[b].descriptorCount = 1;
            if (b < 3) {
                writes[b].descriptorType = vk::DescriptorType::eUniformBuffer;
                writes[b].pBufferInfo = buffers[b];
            } else {
                writes[b].descriptorType = vk::DescriptorType::eCombinedImageSampler;
                writes[b].pImageInfo = &images[b - 3];
            }
        }
        // Modo compatible: el set llega al 7 (aqui el cubo de la camara;
        // bindCompatPlacedProbe pone el de la sonda colocada del frame), sin
        // la otra sonda ni la luz volumetrica.
        device_.handle().updateDescriptorSets(
            vk::ArrayProxy<const vk::WriteDescriptorSet>(
                std::min(SkinnedPass::glassBindingCount(), SkinnedPass::kGlassClusterBinding), writes.data()),
            nullptr);
        // Las luces por clusteres de este frame (iluminacion y vidrio).
        writeLightClusterDescriptors(i);
    }
    writeGlassTargets();
    // El fondo visto a traves del agua: su color y su normal, sin la luz de fuera.
    water_pass_.setSurface({*lighting_pass_.sampler(), *gbuffer_.albedo().view(), vk::ImageLayout::eShaderReadOnlyOptimal},
                           {*lighting_pass_.sampler(), *gbuffer_.normal().view(), vk::ImageLayout::eShaderReadOnlyOptimal});
    std::array<vk::Buffer, kMaxFramesInFlight> cameras{};
    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) cameras[i] = *camera_buffers_[i].handle();
    water_sight_.setTargets(device_, cameras, sizeof(GpuCamera), *lighting_pass_.sampler(), gbuffer_.depth(), scene_color_,
                            glass_source_);
}

void VulkanRenderer::updatePostDescriptors() {
    // Los sets de cada ojo con las historias de ese ojo: si llegara a mitad
    // del ojo derecho, primero se deshace el cambio (y se rehace al salir).
    struct EyeStateRest {
        VulkanRenderer& renderer;
        bool swapped;
        ~EyeStateRest() {
            if (swapped) renderer.swapEyeState();
        }
    } rest{*this, eye_state_swapped_};
    if (rest.swapped) swapEyeState();
    // Las del ojo derecho (sin casco no existen: sus sets apuntan a las del
    // izquierdo y no se usan).
    const auto eye_image = [](std::uint32_t eye, const VulkanImage& left, const VulkanImage& right) -> const VulkanImage& {
        return eye == 1 && right.isValid() ? right : left;
    };
    writeDofFocusDescriptors();  // el autoenfoque lee la profundidad del G-buffer
    updateBakedGiSets();         // GI horneada: profundidad y normales nuevas
    const auto write_texture = [&](const vk::raii::DescriptorSet& set, std::uint32_t binding,
                                   const vk::raii::Sampler& sampler, const VulkanImage& image,
                                   vk::ImageLayout layout) {
        vk::DescriptorImageInfo info{};
        info.sampler = *sampler;
        info.imageView = *image.view();
        info.imageLayout = layout;

        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = binding;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(info);
        device_.handle().updateDescriptorSets(write, nullptr);
    };
    // Igual con una vista suelta (las piramides del SSR).
    const auto write_view = [&](const vk::raii::DescriptorSet& set, std::uint32_t binding,
                                const vk::raii::Sampler& sampler, const vk::raii::ImageView& view,
                                vk::ImageLayout layout) {
        vk::DescriptorImageInfo info{};
        info.sampler = *sampler;
        info.imageView = *view;
        info.imageLayout = layout;

        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = binding;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(info);
        device_.handle().updateDescriptorSets(write, nullptr);
    };

    constexpr vk::ImageLayout kRead = vk::ImageLayout::eShaderReadOnlyOptimal;

    // SSAO: camara del frame + profundidad + normales.
    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        vk::DescriptorBufferInfo camera_info{};
        camera_info.buffer = *camera_buffers_[i].handle();
        camera_info.range = sizeof(GpuCamera);

        vk::WriteDescriptorSet write{};
        write.dstSet = *ssao_sets_[i];
        write.dstBinding = 0;
        write.descriptorType = vk::DescriptorType::eUniformBuffer;
        write.setBufferInfo(camera_info);
        device_.handle().updateDescriptorSets(write, nullptr);

        write_texture(ssao_sets_[i], 1, ssao_pass_.sampler(), gbuffer_.depth(),
                      compat::depthReadOnlyLayout());
        write_texture(ssao_sets_[i], 2, ssao_pass_.sampler(), gbuffer_.normal(), kRead);

        // Volumen del aire: camara, luces, cascadas, su mapa (con el
        // muestreador de comparacion de las sombras) y la profundidad. Los
        // demas huecos (10-14 y 16) son de AirVolume.
        if (air_volume_.available()) {
            if (i == 0) {
                air_volume_.bindDepth(device_, *ssao_pass_.sampler(), *gbuffer_.depth().view(), compat::depthReadOnlyLayout());
            }
            const vk::raii::DescriptorSet& air_set = air_volume_.set(i);
            vk::DescriptorBufferInfo lights_info{*light_buffers_[i].handle(), 0, sizeof(GpuLights)};
            vk::DescriptorBufferInfo shadows_info{*shadow_buffers_[i].handle(), 0,
                                                  sizeof(GpuShadows)};
            const std::array<const vk::DescriptorBufferInfo*, 3> buffers = {&camera_info,
                                                                            &lights_info,
                                                                            &shadows_info};
            for (std::uint32_t b = 0; b < 3; ++b) {
                vk::WriteDescriptorSet buffer_write{};
                buffer_write.dstSet = *air_set;
                buffer_write.dstBinding = b;
                buffer_write.descriptorType = vk::DescriptorType::eUniformBuffer;
                buffer_write.setBufferInfo(*buffers[b]);
                device_.handle().updateDescriptorSets(buffer_write, nullptr);
            }
            write_texture(air_set, 3, shadow_map_.sampler(), shadow_map_.image(),
                          compat::depthReadOnlyLayout());
            write_texture(air_set, 4, ssao_pass_.sampler(), gbuffer_.depth(),
                          compat::depthReadOnlyLayout());

            // Sombras de las luces locales (el mismo muestreador de
            // comparacion que las cascadas, como en la iluminacion).
            write_texture(air_set, 5, shadow_map_.sampler(),
                          local_shadow_maps_.spotImage(), compat::depthReadOnlyLayout());
            write_texture(air_set, 6, shadow_map_.sampler(),
                          local_shadow_maps_.pointImage(), compat::depthReadOnlyLayout());
            vk::DescriptorBufferInfo local_info{*local_shadow_buffers_[i].handle(), 0,
                                                sizeof(GpuLocalShadows)};
            vk::WriteDescriptorSet local_write{};
            local_write.dstSet = *air_set;
            local_write.dstBinding = 7;
            local_write.descriptorType = vk::DescriptorType::eUniformBuffer;
            local_write.setBufferInfo(local_info);
            device_.handle().updateDescriptorSets(local_write, nullptr);

            vk::DescriptorBufferInfo sky_info{*ibl_probe_.irradianceBuffer().handle(), 0, VK_WHOLE_SIZE};
            vk::WriteDescriptorSet sky_write{};
            sky_write.dstSet = *air_set;
            sky_write.dstBinding = 8;
            sky_write.descriptorType = vk::DescriptorType::eStorageBuffer;
            sky_write.setBufferInfo(sky_info);
            device_.handle().updateDescriptorSets(sky_write, nullptr);

            vk::DescriptorBufferInfo fog_info{*fog_volume_buffers_[i].handle(), 0, sizeof(GpuFogVolumes)};
            vk::WriteDescriptorSet fog_write{};
            fog_write.dstSet = *air_set;
            fog_write.dstBinding = 9;
            fog_write.descriptorType = vk::DescriptorType::eUniformBuffer;
            fog_write.setBufferInfo(fog_info);
            device_.handle().updateDescriptorSets(fog_write, nullptr);
            // Cuanto cielo ve cada superficie (el alfa de la GI): el aire de un
            // interior es mas oscuro.
            write_texture(air_set, AirVolume::kGiBinding, lighting_pass_.sampler(), gi_image_, vk::ImageLayout::eGeneral);
            // El cielo que se ve de fondo (la niebla coge su color) y la sombra
            // de las nubes, los mismos de la iluminacion.
            write_texture(air_set, AirVolume::kSkyBinding, lighting_pass_.sampler(), sky_lut_, kRead);
            write_texture(air_set, AirVolume::kCloudShadowBinding, lighting_pass_.sampler(), clouds_.shadow(), VolumetricClouds::kLayout);
        }

        // SSGI: camara + profundidad + normales + imagen del frame anterior
        // (la historia de la vista principal, su nivel 0).
        vk::WriteDescriptorSet ssgi_camera = write;
        ssgi_camera.dstSet = *ssgi_sets_[i];
        device_.handle().updateDescriptorSets(ssgi_camera, nullptr);
        write_texture(ssgi_sets_[i], 1, rain_sampler_, gi_guide_, vk::ImageLayout::eGeneral);  // (entera: sin filtro)
        write_texture(ssgi_sets_[i], 2, ssgi_pass_.sampler(), gbuffer_.normal(), kRead);
        write_view(ssgi_sets_[i], 3, ssgi_pass_.sampler(), ssr_pyramids_.colorView(), kRead);
        for (std::uint32_t cube = 0; cube < ReflectionProbe::kCubeCount; ++cube) {
            vk::DescriptorImageInfo probe_info{};
            probe_info.sampler = *reflection_probe_.sampler();
            probe_info.imageView = *reflection_probe_.view(cube);
            probe_info.imageLayout = kRead;
            vk::WriteDescriptorSet probe_write{};
            probe_write.dstSet = *ssgi_sets_[i];
            probe_write.dstBinding = 4 + cube;
            probe_write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
            probe_write.setImageInfo(probe_info);
            device_.handle().updateDescriptorSets(probe_write, nullptr);
        }

        // SSR: camara, profundidad, normales, la historia con sus mips
        // (trilineal: el mip del cono de la rugosidad) y la piramide de
        // profundidad minima (vive en General).
        vk::WriteDescriptorSet ssr_camera = write;
        ssr_camera.dstSet = *ssr_sets_[i];
        device_.handle().updateDescriptorSets(ssr_camera, nullptr);
        write_texture(ssr_sets_[i], 1, ssr_pass_.sampler(), gbuffer_.depth(),
                      compat::depthReadOnlyLayout());
        write_texture(ssr_sets_[i], 2, ssr_pass_.sampler(), gbuffer_.normal(), kRead);
        write_view(ssr_sets_[i], 3, ssr_pyramids_.colorSampler(), ssr_pyramids_.colorView(), kRead);
        write_view(ssr_sets_[i], 4, ssr_pyramids_.depthSampler(), ssr_pyramids_.depthView(),
                   vk::ImageLayout::eGeneral);

        // Filtro espacial del SSR (los sets de los dos ojos de VR son iguales:
        // ya no tiene historia).
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            const vk::raii::DescriptorSet& resolve_set = ssr_resolve_sets_[i + eye * kMaxFramesInFlight];
            vk::WriteDescriptorSet resolve_camera = write;
            resolve_camera.dstSet = *resolve_set;
            device_.handle().updateDescriptorSets(resolve_camera, nullptr);
            write_texture(resolve_set, 1, ssr_resolve_pass_.sampler(), gbuffer_.depth(),
                          compat::depthReadOnlyLayout());
            write_texture(resolve_set, 2, ssr_resolve_pass_.sampler(), ssr_raw_, kRead);
            write_texture(resolve_set, 3, ssr_resolve_pass_.sampler(), gbuffer_.normal(), kRead);
        }

        // Trazado de rayos: camara, luces, G-buffer, imagen anterior, salidas
        // y entorno.
        if (device_.rayTracingSupported()) {
            RayTracing::FrameInputs inputs{};
            inputs.camera = &camera_buffers_[i];
            inputs.lights = &light_buffers_[i];
            inputs.depth = *gbuffer_.depth().view();
            inputs.normal = *gbuffer_.normal().view();
            // La historia de la vista principal (su nivel 0), como el SSGI.
            inputs.previous_color = *ssr_pyramids_.colorView();
            inputs.gi_output = *gi_raw_.view();
            inputs.reflection_output = *ssr_raw_.view();
            inputs.environment = *ibl_probe_.environmentView();
            inputs.albedo = *gbuffer_.albedo().view();
            inputs.material = *gbuffer_.material().view();
            inputs.shading = *gbuffer_.shading().view();
            // En tiempo real escribe donde irian los reflejos: la iluminacion
            // los lee de ahi (recordPathTraceRealtimePass). La referencia, la
            // imagen de la escena.
            inputs.path_output = (rt_targets_key_ & 6u) == 4u ? *ssr_image_.view() : *scene_color_.view();
            inputs.accumulation = *path_tracing_accumulation_.view();
            inputs.shadow_output = *rt_shadow_mask_.view();
            inputs.cloud_shadow = *clouds_.shadow().view();
            inputs.clouds = *clouds_.result().view();
            inputs.air = *air_volume_.view();
            inputs.air_sampler = *air_volume_.sampler();
            inputs.plant_shadow = terrain_pass_.plantShadowView();
            inputs.plant_shadow_sampler = terrain_pass_.plantShadowSampler();
            inputs.sampler = *ssgi_pass_.sampler();
            inputs.environment_sampler = *ibl_probe_.sampler();
            ray_tracing_.updateFrameSet(device_, i, inputs);
        }

        // --- Filtro SVGF de la GI ---
        const auto write_storage_image = [&](const vk::raii::DescriptorSet& set,
                                             std::uint32_t binding, const VulkanImage& image) {
            vk::DescriptorImageInfo info{};
            info.imageView = *image.view();
            info.imageLayout = vk::ImageLayout::eGeneral;
            vk::WriteDescriptorSet storage_write{};
            storage_write.dstSet = *set;
            storage_write.dstBinding = binding;
            storage_write.descriptorType = vk::DescriptorType::eStorageImage;
            storage_write.setImageInfo(info);
            device_.handle().updateDescriptorSets(storage_write, nullptr);
        };
        constexpr vk::ImageLayout kGeneral = vk::ImageLayout::eGeneral;

        // --- Guias de Ray Reconstruction ---
        if (!rr_guides_sets_.empty()) {
            const vk::raii::DescriptorSet& guides_set = rr_guides_sets_[i];
            vk::WriteDescriptorSet guides_camera = write;
            guides_camera.dstSet = *guides_set;
            device_.handle().updateDescriptorSets(guides_camera, nullptr);
            const vk::raii::Sampler& guides_sampler = rr_guides_pass_.sampler();
            write_texture(guides_set, 1, guides_sampler, gbuffer_.depth(), compat::depthReadOnlyLayout());
            write_texture(guides_set, 2, guides_sampler, gbuffer_.normal(), kRead);
            write_texture(guides_set, 3, guides_sampler, gbuffer_.albedo(), kRead);
            write_texture(guides_set, 4, guides_sampler, gbuffer_.material(), kRead);
            write_texture(guides_set, 5, guides_sampler, gbuffer_.shading(), kRead);
            write_storage_image(guides_set, 6, rr_diffuse_albedo_);
            write_storage_image(guides_set, 7, rr_specular_albedo_);
            write_storage_image(guides_set, 8, rr_normal_roughness_);
        }

        // Guia: profundidad y normal del G-buffer -> las dos juntas a media
        // resolucion.
        {
            const vk::raii::DescriptorSet& guide_set = gi_guide_sets_[i];
            vk::WriteDescriptorSet guide_camera = write;
            guide_camera.dstSet = *guide_set;
            device_.handle().updateDescriptorSets(guide_camera, nullptr);
            write_texture(guide_set, 1, rain_sampler_, gbuffer_.depth(), compat::depthReadOnlyLayout());
            write_texture(guide_set, 2, rain_sampler_, gbuffer_.normal(), kRead);
            write_storage_image(guide_set, 3, gi_guide_);
        }

        // Temporal: raw (este frame) + historia -> acumulada, momentos, varianza
        // (cada ojo de VR con su historia).
        const vk::raii::Sampler& gi_sampler = gi_temporal_pass_.sampler();
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            const vk::raii::DescriptorSet& temporal_set = gi_temporal_sets_[i + eye * kMaxFramesInFlight];
            vk::WriteDescriptorSet temporal_camera = write;
            temporal_camera.dstSet = *temporal_set;
            device_.handle().updateDescriptorSets(temporal_camera, nullptr);
            write_texture(temporal_set, 1, gi_sampler, gbuffer_.depth(),
                          compat::depthReadOnlyLayout());
            write_texture(temporal_set, 2, gi_sampler, gi_raw_, kRead);
            write_texture(temporal_set, 3, gi_sampler, eye_image(eye, gi_history_, xr_eye1_.gi_history), kGeneral);
            write_texture(temporal_set, 4, gi_sampler,
                          eye_image(eye, gi_moments_history_, xr_eye1_.gi_moments_history), kGeneral);
            write_storage_image(temporal_set, 5, gi_temporal_);
            write_storage_image(temporal_set, 6, gi_moments_);
            write_storage_image(temporal_set, 7, gi_variance_);
        }

        // A trous: la primera pasada es la historia del color (como en SVGF),
        // salvo en las caras de la sonda, que no deben tocarla. Variantes: 0 la
        // vista (ojo izquierdo), 1 la sonda, 2 el ojo derecho de VR.
        for (std::uint32_t variant = 0; variant < 3; ++variant) {
            // Entrada de cada pasada = salida de la anterior: acumulada ->
            // primera salida -> ping-pong entre gi_filter_[1] y [0] -> resultado.
            const VulkanImage& first_output = variant == 1   ? gi_filter_[0]
                                              : variant == 2 ? eye_image(1, gi_history_, xr_eye1_.gi_history)
                                                             : gi_history_;
            std::array<const VulkanImage*, kGiAtrousIterations + 1> colors{};
            std::array<const VulkanImage*, kGiAtrousIterations + 1> variances{};
            for (std::uint32_t k = 0; k <= kGiAtrousIterations; ++k) {
                colors[k] = k == 0                     ? &gi_temporal_
                            : k == 1                   ? &first_output
                            : k == kGiAtrousIterations ? &gi_image_
                                                       : &gi_filter_[k % 2 == 0 ? 1 : 0];
                variances[k] = k == 0 ? &gi_variance_ : &gi_filter_variance_[k % 2 == 1 ? 0 : 1];
            }
            for (std::uint32_t iteration = 0; iteration < kGiAtrousIterations; ++iteration) {
                const vk::raii::DescriptorSet& set =
                    gi_atrous_sets_[(i * 3 + variant) * kGiAtrousIterations + iteration];
                write_texture(set, 0, rain_sampler_, gi_guide_, kGeneral);
                write_texture(set, 1, gi_sampler, *colors[iteration], kGeneral);
                write_texture(set, 2, gi_sampler, *variances[iteration], kGeneral);
                write_storage_image(set, 3, *colors[iteration + 1]);
                write_storage_image(set, 4, *variances[iteration + 1]);
            }
        }

        // --- Filtros de las sombras y los reflejos por rayos ---
        if (device_.rayTracingSupported() && !rt_shadow_temporal_sets_.empty()) {
            const vk::raii::Sampler& rt_sampler = rt_shadow_temporal_pass_.sampler();
            for (std::uint32_t eye = 0; eye < 2; ++eye) {
                // Sombras: mascara de este frame + historia -> acumulada.
                const vk::raii::DescriptorSet& shadow_set = rt_shadow_temporal_sets_[i + eye * kMaxFramesInFlight];
                vk::WriteDescriptorSet shadow_camera = write;
                shadow_camera.dstSet = *shadow_set;
                device_.handle().updateDescriptorSets(shadow_camera, nullptr);
                write_texture(shadow_set, 1, rt_sampler, gbuffer_.depth(), compat::depthReadOnlyLayout());
                write_texture(shadow_set, 2, rt_sampler, gbuffer_.normal(), kRead);
                write_texture(shadow_set, 3, rt_sampler, rt_shadow_mask_, kRead);
                // (Entera: sin filtro lineal.)
                write_texture(shadow_set, 4, rain_sampler_, eye_image(eye, rt_shadow_history_, xr_eye1_.rt_shadow_history),
                              kGeneral);
                write_storage_image(shadow_set, 5, rt_shadow_accum_);
                write_texture(shadow_set, 6, rain_sampler_, gbuffer_.velocity(), kRead);
                write_texture(shadow_set, 7, rain_sampler_,
                              eye_image(eye, rt_shadow_depth_history_, xr_eye1_.rt_shadow_depth_history), kGeneral);
                write_storage_image(shadow_set, 8, rt_shadow_penumbra_);

                // Filtro espacial de la penumbra: historia (lo acumulado sin
                // filtrar) -> acumulada; y la profundidad de la historia.
                const vk::raii::DescriptorSet& spatial_set = rt_shadow_spatial_sets_[i + eye * kMaxFramesInFlight];
                vk::WriteDescriptorSet spatial_camera = write;
                spatial_camera.dstSet = *spatial_set;
                device_.handle().updateDescriptorSets(spatial_camera, nullptr);
                write_texture(spatial_set, 1, rt_sampler, gbuffer_.depth(), compat::depthReadOnlyLayout());
                write_texture(spatial_set, 2, rt_sampler, gbuffer_.normal(), kRead);
                write_texture(spatial_set, 3, rain_sampler_, eye_image(eye, rt_shadow_history_, xr_eye1_.rt_shadow_history),
                              kGeneral);
                write_texture(spatial_set, 4, rain_sampler_, rt_shadow_penumbra_, kGeneral);
                write_storage_image(spatial_set, 5, rt_shadow_accum_);
                write_storage_image(spatial_set, 6,
                                    eye_image(eye, rt_shadow_depth_history_, xr_eye1_.rt_shadow_depth_history));

                // Reflejos: el de este frame + historia (color y momentos) ->
                // acumulado y momentos.
                const vk::raii::DescriptorSet& reflection_set =
                    rt_reflection_temporal_sets_[i + eye * kMaxFramesInFlight];
                vk::WriteDescriptorSet reflection_camera = write;
                reflection_camera.dstSet = *reflection_set;
                device_.handle().updateDescriptorSets(reflection_camera, nullptr);
                write_texture(reflection_set, 1, rt_sampler, gbuffer_.depth(), compat::depthReadOnlyLayout());
                write_texture(reflection_set, 2, rt_sampler, gbuffer_.normal(), kRead);
                write_texture(reflection_set, 3, rt_sampler, ssr_raw_, kRead);
                write_texture(reflection_set, 4, rt_sampler,
                              eye_image(eye, rt_reflection_history_, xr_eye1_.rt_reflection_history), kGeneral);
                write_texture(reflection_set, 5, rt_sampler,
                              eye_image(eye, rt_reflection_moments_history_, xr_eye1_.rt_reflection_moments_history),
                              kGeneral);
                write_storage_image(reflection_set, 6, rt_reflection_temporal_);
                write_storage_image(reflection_set, 7, rt_reflection_moments_);
                write_texture(reflection_set, 8, rt_sampler, gbuffer_.velocity(), kRead);
                write_storage_image(reflection_set, 9, rt_reflection_aux_);
            }
            // A trous: acumulado -> rt_reflection_filter_ -> rt_reflection_temporal_
            // (ya copiado a la historia: libre) -> rt_reflection_filter_ ->
            // ssr_image_ (lo lee la iluminacion).
            static_assert(kReflectionAtrousIterations == 4, "el ping-pong de los reflejos es de cuatro pasadas");
            for (std::uint32_t iteration = 0; iteration < kReflectionAtrousIterations; ++iteration) {
                const vk::raii::DescriptorSet& set = rt_reflection_atrous_sets_[i * kReflectionAtrousIterations + iteration];
                const bool last = iteration + 1 == kReflectionAtrousIterations;
                const VulkanImage& input = iteration % 2 == 0 ? rt_reflection_temporal_ : rt_reflection_filter_;
                const VulkanImage& output = last ? ssr_image_ : (iteration % 2 == 0 ? rt_reflection_filter_ : rt_reflection_temporal_);
                vk::WriteDescriptorSet atrous_camera = write;
                atrous_camera.dstSet = *set;
                device_.handle().updateDescriptorSets(atrous_camera, nullptr);
                write_texture(set, 1, rt_sampler, gbuffer_.depth(), compat::depthReadOnlyLayout());
                write_texture(set, 2, rt_sampler, gbuffer_.normal(), kRead);
                write_texture(set, 3, rt_sampler, input, kGeneral);
                write_storage_image(set, 4, output);
                write_texture(set, 5, rt_sampler, rt_reflection_aux_, kGeneral);
            }
        }

        // Nubes: la camara, la profundidad y la LUT del cielo de este frame.
        clouds_.bind(device_, i, *camera_buffers_[i].handle(), sizeof(GpuCamera), gbuffer_.depth(), sky_lut_, ibl_probe_);
        if (i == 0) transparent_fog_.bindClouds(device_, lighting_pass_.sampler(), *clouds_.result().view(), *clouds_.shadow().view());
    }

    // Bloom: cada nivel de bajada lee el anterior (el primero, la imagen HDR);
    // cada subida lee el nivel mas pequeno y se suma al siguiente.
    for (std::uint32_t level = 0; level < kBloomLevels; ++level) {
        const VulkanImage& source = (level == 0) ? postSource() : bloom_levels_[level - 1];
        write_texture(bloom_down_sets_[level], 0, bloom_down_pass_.sampler(), source, kRead);
    }
    for (std::uint32_t level = 1; level < kBloomLevels; ++level) {
        write_texture(bloom_up_sets_[level - 1], 0, bloom_up_pass_.sampler(),
                      bloom_levels_[level], kRead);
    }

    const auto write_storage = [&](const vk::raii::DescriptorSet& set, std::uint32_t binding,
                                   const VulkanBuffer& buffer) {
        vk::DescriptorBufferInfo info{};
        info.buffer = *buffer.handle();
        info.range = VK_WHOLE_SIZE;

        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = binding;
        write.descriptorType = vk::DescriptorType::eStorageBuffer;
        write.setBufferInfo(info);
        device_.handle().updateDescriptorSets(write, nullptr);
    };

    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        write_texture(composite_sets_[i], 0, composite_pass_.sampler(), postSource(), kRead);
        write_texture(composite_sets_[i], 1, composite_pass_.sampler(), bloom_levels_[0], kRead);
        write_texture(composite_sets_[i], 2, composite_pass_.sampler(), light_shafts_, kRead);
        write_storage(composite_sets_[i], 3, exposure_buffer_);
        write_texture(composite_sets_[i], 5, composite_pass_.sampler(), distortion_, kRead);
        write_texture(composite_sets_[i], 6, composite_pass_.sampler(), gbuffer_.depth(),
                      compat::depthReadOnlyLayout());

        vk::DescriptorBufferInfo settings_info{};
        settings_info.buffer = *composite_buffers_[i].handle();
        settings_info.range = sizeof(GpuCompositeSettings);
        vk::WriteDescriptorSet settings_write{};
        settings_write.dstSet = *composite_sets_[i];
        settings_write.dstBinding = 4;
        settings_write.descriptorType = vk::DescriptorType::eUniformBuffer;
        settings_write.setBufferInfo(settings_info);
        device_.handle().updateDescriptorSets(settings_write, nullptr);
    }

    write_texture(outline_sets_[0], 0, outline_pass_.sampler(), outline_mask_, kRead);
    write_texture(game_outline_sets_[0], 0, game_outline_pass_.sampler(), outline_mask_, kRead);

    write_texture(light_shaft_sets_[0], 0, light_shaft_pass_.sampler(), gbuffer_.depth(),
                  compat::depthReadOnlyLayout());
    write_texture(light_shaft_sets_[0], 1, light_shaft_pass_.sampler(), postSource(), kRead);
    write_texture(camera_fx_sets_[0], 0, camera_fx_pass_.sampler(), camera_fx_source_, kRead);
    write_texture(camera_fx_sets_[0], 1, camera_fx_pass_.sampler(), gbuffer_.depth(),
                  compat::depthReadOnlyLayout());
    write_texture(camera_fx_sets_[0], 2, camera_fx_pass_.sampler(), gbuffer_.velocity(), kRead);
    write_texture(camera_fx_sets_[0], 3, dof_tiles_pass_.sampler(), dof_tiles_, kRead);
    write_texture(dof_tiles_sets_[0], 0, dof_tiles_pass_.sampler(), gbuffer_.depth(),
                  compat::depthReadOnlyLayout());

    write_texture(histogram_sets_[0], 0, histogram_pass_.sampler(), postSource(), kRead);

    // Escalado: la escena (interna), su profundidad y movimiento y la historia
    // (la de cada ojo de VR).
    for (std::uint32_t eye = 0; eye < 2; ++eye) {
        write_texture(taa_sets_[eye], 0, taa_pass_.sampler(), scene_color_, kRead);
        write_texture(taa_sets_[eye], 1, taa_pass_.sampler(), gbuffer_.depth(), compat::depthReadOnlyLayout());
        write_texture(taa_sets_[eye], 2, taa_pass_.sampler(), gbuffer_.velocity(), kRead);
        write_texture(taa_sets_[eye], 3, taa_pass_.sampler(), eye_image(eye, taa_history_, xr_eye1_.taa_history), kRead);
    }
    write_texture(upscaler_motion_sets_[0], 0, upscaler_motion_pass_.sampler(), gbuffer_.depth(),
                  compat::depthReadOnlyLayout());
    write_texture(upscaler_motion_sets_[0], 1, upscaler_motion_pass_.sampler(), gbuffer_.velocity(), kRead);
    write_texture(upscaler_reactive_sets_[0], 0, upscaler_reactive_pass_.sampler(), scene_color_, kRead);
    write_texture(easu_sets_[0], 0, easu_pass_.sampler(), scene_color_, kRead);
    write_texture(rcas_sets_[0], 0, rcas_pass_.sampler(), upscale_target_, kRead);
    // Cadena corta: la composicion lee la imagen HDR interna (no la escalada).
    writeColorLutDescriptors();  // binding 7 de la composicion (las dos cadenas)
    writeOutputDescriptors();    // salida HDR
    for (std::uint32_t i = 0; i < kMaxFramesInFlight && i < early_composite_sets_.size(); ++i) {
        write_texture(early_composite_sets_[i], 0, composite_pass_.sampler(), scene_color_, kRead);
        write_texture(early_composite_sets_[i], 1, composite_pass_.sampler(), bloom_levels_[0], kRead);
        write_texture(early_composite_sets_[i], 2, composite_pass_.sampler(), light_shafts_, kRead);
        write_storage(early_composite_sets_[i], 3, exposure_buffer_);
        write_texture(early_composite_sets_[i], 5, composite_pass_.sampler(), distortion_, kRead);
        write_texture(early_composite_sets_[i], 6, composite_pass_.sampler(), gbuffer_.depth(),
                      compat::depthReadOnlyLayout());
        vk::DescriptorBufferInfo settings_info{};
        settings_info.buffer = *composite_buffers_[i].handle();
        settings_info.range = sizeof(GpuCompositeSettings);
        vk::WriteDescriptorSet settings_write{};
        settings_write.dstSet = *early_composite_sets_[i];
        settings_write.dstBinding = 4;
        settings_write.descriptorType = vk::DescriptorType::eUniformBuffer;
        settings_write.setBufferInfo(settings_info);
        device_.handle().updateDescriptorSets(settings_write, nullptr);
    }
    if (!early_easu_sets_.empty()) {
        write_texture(early_easu_sets_[0], 0, easu_ldr_pass_.sampler(), early_ldr_, kRead);
        writePsxPresentDescriptor();
        write_texture(early_rcas_sets_[0], 0, rcas_ldr_pass_.sampler(), early_upscaled_, kRead);
    }
    // Cadena corta con auto-exposicion: el histograma de la imagen HDR interna.
    if (!early_histogram_sets_.empty()) {
        write_texture(early_histogram_sets_[0], 0, histogram_pass_.sampler(), scene_color_, kRead);
        write_storage(early_histogram_sets_[0], 1, histogram_buffer_);
    }
    write_storage(histogram_sets_[0], 1, histogram_buffer_);

    write_storage(exposure_average_sets_[0], 0, histogram_buffer_);
    write_storage(exposure_average_sets_[0], 1, exposure_buffer_);
    writeGlassTargets();  // (updateFrameSet de los rayos ha pisado los del vidrio)
}

vk::Extent2D VulkanRenderer::outputExtent() const {
    if (xr_output_extent_.width > 0 && xr_output_extent_.height > 0) return xr_output_extent_;
    if (view_extent_request_.width > 0 && view_extent_request_.height > 0) return view_extent_request_;
    const vk::Extent2D extent = swapchain_.extent();
    if (extent.width > 0 && extent.height > 0) return extent;
    // Sin swapchain (ventana minimizada al arrancar): destinos provisionales
    // del tamano pedido de la ventana; se rehacen al recuperar el area.
    return vk::Extent2D{std::clamp(window_width_, 16u, 8192u), std::clamp(window_height_, 16u, 8192u)};
}

void VulkanRenderer::setViewExtent(std::uint32_t width, std::uint32_t height) {
    vk::Extent2D request{0, 0};
    if (width > 0 && height > 0) request = vk::Extent2D{std::clamp(width, 16u, 8192u), std::clamp(height, 16u, 8192u)};
    if (request == view_extent_request_) return;
    view_extent_request_ = request;
    targets_dirty_ = true;
}

// Solo los destinos de la escena (otro tamano de vista): la swapchain se queda.
void VulkanRenderer::recreateRenderTargets() {
    targets_dirty_ = false;
    if (!swapchain_.isValid()) return;
    // (Al empezar el frame o antes de el: solo los frames en vuelo.)
    if (replaceWaitsWholeGpu()) {
        device_.waitIdle();
    } else {
        waitFramesInFlight();
    }
    applyEffectiveGraphics();  // otro tamano: otro tope de VRAM
    targets_dirty_ = false;    // (se rehacen ahora)
    computeRenderExtent();
    gbuffer_.create(device_, render_extent_);
    createRenderTargets();
    updateLightingDescriptors();
    updatePostDescriptors();
    taa_history_valid_ = false;
    jitter_index_ = 0;
    {
        // Otro tamano no es otra vista: la exposicion se conserva.
        const bool keep_exposure_reset = exposure_reset_pending_;
        invalidateHistory();
        exposure_reset_pending_ = keep_exposure_reset;
    }
    ++scene_image_generation_;
}

void VulkanRenderer::computeRenderExtent() {
    if (psx()) {
        render_extent_ = psxRenderExtent();
        upscaling_ = true;  // (recordPsxPost)
        return;
    }
    const vk::Extent2D output = outputExtent();
    const float scale = renderScale(graphics_);
    render_extent_ = vk::Extent2D{
        std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(output.width) * scale))),
        std::max(1u, static_cast<std::uint32_t>(std::lround(static_cast<float>(output.height) * scale)))};
    upscaling_ = graphics_.upscaler != Upscaler::Off;
    // Otra resolucion interna: otro sesgo de mips (desiredTextureFiltering).
    if (desiredTextureFiltering() != applied_texture_filtering_) texture_filtering_dirty_ = true;
}

std::uint32_t VulkanRenderer::desiredShadowResolution() const {
    // Con el trazado completo en tiempo real las sombras de lo que se ve salen
    // de los rayos: los mapas solo los leen el aire, el agua y los vidrios. Con
    // 2048 sobra, y la memoria hace falta para el trazado.
    if (pathTracingRealtimeWanted()) {
        const int wanted = user_graphics_.shadow_resolution > 0 ? user_graphics_.shadow_resolution
                                                                : static_cast<int>(shadowResolutionFor(hardware_.tier));
        return static_cast<std::uint32_t>(std::clamp(wanted, 512, 2048));
    }
    if (user_graphics_.shadow_resolution > 0) {
        return static_cast<std::uint32_t>(std::clamp(user_graphics_.shadow_resolution, 512, shadow_memory_tight_ ? 4096 : 8192));
    }
    // Movil: la imagen del juego es de 720-1080 lineas y cada cascada se
    // escribe entera en memoria (en una GPU de movil, lo caro): 1024 en Baja
    // y Media (4 MB por cascada en vez de 9), 1536 en Alta, 2048 en Ultra.
    // (Baja: 512. Con 35 m de alcance cada cascada cubre poco y en una Mali
    // las sombras de los voxeles eran 30-45 ms con 1024.)
    if (mobile_level_ >= 0) return mobile_level_ == 0 ? 512u : mobile_level_ == 1 ? 1024u : mobile_level_ == 2 ? 1536u : 2048u;
    const std::uint32_t automatic = shadowResolutionFor(hardware_.tier);
    return shadow_memory_tight_ ? std::min(automatic, 4096u) : automatic;
}

void VulkanRenderer::watchShadowMemory(std::uint64_t used, std::uint64_t limit, bool crowded) {
    if (shadow_memory_tight_ || limit == 0) return;
    // Pasada de largo, o justa y con las texturas ya a menos de la mitad.
    const bool over = used > limit || (crowded && texture_pixel_scale_ > 1.9f);
    shadow_memory_over_ = over ? shadow_memory_over_ + 1 : 0;
    if (shadow_memory_over_ < 6 || shadow_map_.resolution() < 4096) return;
    shadow_memory_tight_ = true;
    if (shadowMapOutdated()) {
        std::cout << "[Vulkan] Memoria de video llena (" << used / (1024 * 1024) << " de " << limit / (1024 * 1024)
                  << " MB): las sombras del sol bajan de " << shadow_map_.resolution() << " a " << desiredShadowResolution()
                  << " para dejar sitio a las texturas\n";
        shadow_map_dirty_ = settings_dirty_ = true;  // applyPendingResize
    }
}

void VulkanRenderer::forgetShadowMemory() {
    shadow_memory_over_ = 0;
    if (!shadow_memory_tight_) return;
    shadow_memory_tight_ = false;
    if (initialized_ && shadowMapOutdated()) shadow_map_dirty_ = settings_dirty_ = true;
}

std::uint32_t VulkanRenderer::desiredTextureSize() const {
    if (user_graphics_.texture_max_size > 0) {
        return static_cast<std::uint32_t>(std::clamp(user_graphics_.texture_max_size, 256, 16384));
    }
    // Movil: la memoria es la del telefono entero (2-4 GB en la gama baja) y
    // sin BC las texturas van sin comprimir. Una de 2048 son 21 MB con mips;
    // de 1024, 5. En una imagen de 720 lineas apenas se distinguen.
    if (mobile_level_ >= 0) return mobile_level_ <= 1 ? 1024u : 2048u;
    return textureSizeFor(hardware_.tier);
}

void VulkanRenderer::setFrameRateCap(float fps) {
    const float cap = std::isfinite(fps) && fps > 0.0f ? fps : 0.0f;
    if (cap == frame_rate_cap_) return;
    frame_rate_cap_ = cap;
    if (!xr_budget_applied_) budget_.setTargetFps(desktopTargetFps());
}

void VulkanRenderer::setGameUnlit(bool unlit) {
    // UNLIT: ver VulkanRenderer.h.
    if (unlit == game_unlit_) return;
    game_unlit_ = unlit;
    std::cout << "[Vulkan] Modo de dibujo del juego: " << (unlit ? "Unlit (luz minima)" : "Lit") << "\n";
    // Medir de nuevo (el coste cambia mucho) y el post-proceso con lo que este modo apaga.
    budget_.reset();
    post_ = mobilePost(budget_.apply(firePost(user_post_)));
    // Otro escalador (sin los temporales): se rehacen los destinos si hace falta.
    if (initialized_) applyEffectiveGraphics();
    // Al volver a Lit, el cielo y el IBL enseguida (no esperan su turno de 1 de cada 30).
    sky_frames_skipped_ = 1000;
    path_tracing_reset_ = true;
}

// Ray Reconstruction no admite resolucion dinamica: lo que pida el presupuesto
// va al modo de DLSS mas cercano (DLAA, Calidad, Equilibrado, Rendimiento), que
// se rehace una vez y no en cada paso. `base` es la escala elegida.
static float rayReconstructionScale(float base, float budget) {
    static constexpr float kModes[] = {1.0f, 2.0f / 3.0f, 0.58f, 0.5f};
    const float wanted = base * budget;
    for (const float mode : kModes) {
        if (mode <= base + 0.005f && wanted >= mode - 0.04f) return std::min(mode / base, 1.0f);
    }
    return std::min(kModes[3] / base, 1.0f);
}

void VulkanRenderer::setGraphicsSettings(const GraphicsSettings& settings) {
    const bool changed = !(settings == user_graphics_);
    if (changed) rr_budget_scale_ = 1.0f;
    user_graphics_ = settings;
    if (changed) forgetShadowMemory();
    asset::setMaxTextureSize(desiredTextureSize());
    updateRenderScaleStart();  // antes del reinicio: parte de ahi
    budget_.setEnabled(settings.adaptive);
    if (!xr_budget_applied_) budget_.setTargetFps(desktopTargetFps());
    // Lo que el presupuesto adaptativo ya habia bajado (resolucion, efectos)
    // seguia bajado con los ajustes nuevos hasta reiniciar: se vuelve a medir.
    if (changed) budget_.reset();
    // Otro mapa de sombras: se rehace con los destinos (applyPendingResize).
    if (initialized_ && shadowMapOutdated()) {
        shadow_map_dirty_ = true;
        settings_dirty_ = true;
    }
    // Otro filtrado de texturas: se rehacen los samplers al empezar el frame.
    if (desiredTextureFiltering() != applied_texture_filtering_) texture_filtering_dirty_ = true;
    applyEffectiveGraphics();
}

std::uint32_t VulkanRenderer::maxTextureAnisotropy() const {
    if (!initialized_ || !device_.physicalDevice().getFeatures().samplerAnisotropy) return 1;
    const float limit = device_.physicalDevice().getProperties().limits.maxSamplerAnisotropy;
    return static_cast<std::uint32_t>(std::clamp(limit, 1.0f, 16.0f));
}

std::uint32_t VulkanRenderer::autoTextureAnisotropy() const {
    // Movil: el ancho de banda es lo que mas cuesta (2x en Baja y Media, 4x
    // en Alta y Ultra).
    if (mobile_level_ >= 0) return mobile_level_ <= 1 ? 2u : 4u;
    return anisotropyFor(hardware_.tier);
}

TextureFiltering VulkanRenderer::desiredTextureFiltering() const {
    TextureFiltering filtering;
    const int wanted = user_graphics_.texture_filtering > 0 ? user_graphics_.texture_filtering
                                                            : static_cast<int>(autoTextureAnisotropy());
    filtering.anisotropy = static_cast<float>(std::clamp(wanted, 1, 16));
    filtering.lod_bias = std::isfinite(user_graphics_.texture_lod_bias)
                             ? std::clamp(user_graphics_.texture_lod_bias, -1.0f, 2.0f)
                             : 0.0f;
    // Dibujando por debajo de la salida (escalador, presupuesto, VR): las
    // texturas eligen mips para la imagen pequena y, escaladas, salian
    // borrosas. Se compensa con log2(interna / salida) (FSR, DLSS).
    // Con la escala sin el presupuesto (mip_bias_scale_, applyEffectiveGraphics):
    // el presupuesto cambia la resolucion a menudo y cada sesgo distinto era
    // rehacer los samplers con la GPU parada (tiron). Lo que el presupuesto
    // baja de mas sale algo mas suave hasta que vuelve a subir.
    float bias = upscaleMipBias(mip_bias_scale_, mip_bias_upscaler_);
    // Movil Baja y Media: sin sesgo negativo (a media resolucion era -1: leer
    // mips el doble de grandes, 4x de ancho de banda de texturas).
    if (mobile_level_ >= 0 && mobile_level_ <= 1) bias = std::max(bias, 0.0f);
    if (bias != 0.0f) filtering.lod_bias = std::clamp(filtering.lod_bias + bias, -2.0f, 2.0f);
    return filtering;
}

// Detalle de cerca de los modelos (CloseDetail.h, close_detail.glsl): su imagen,
// una para todos los materiales. El modo compatible no la tiene.
void VulkanRenderer::createCloseDetail() {
    if (compat::lite()) return;
    const std::vector<std::uint8_t> image = asset::closeDetailImage();
    close_detail_.create(device_, asset::kCloseDetailSize, asset::kCloseDetailSize, image.data());
    close_detail_.setName("detalle_de_cerca");
    writeCloseDetailDescriptors();
}

// Con el sampler de los materiales: su anisotropico y su sesgo de mips.
void VulkanRenderer::writeCloseDetailDescriptors() {
    if (!*close_detail_.view()) return;
    for (const vk::raii::DescriptorSet& set : skin_sets_) {
        vk::DescriptorImageInfo info{};
        info.sampler = *skinned_pass_.sampler();
        info.imageView = *close_detail_.view();
        info.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        vk::WriteDescriptorSet write{};
        write.dstSet = *set;
        write.dstBinding = SkinnedPass::kCloseDetailBinding;
        write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
        write.setImageInfo(info);
        device_.handle().updateDescriptorSets(write, nullptr);
    }
}

// Con la GPU parada (al empezar el frame, antes de grabar nada): un descriptor
// set no se puede cambiar mientras un frame en vuelo lo usa.
void VulkanRenderer::applyTextureFiltering() {
    texture_filtering_dirty_ = false;
    const TextureFiltering wanted = desiredTextureFiltering();
    if (wanted == applied_texture_filtering_) return;
    // Los hilos del streaming crean modelos con el sampler de la pasada: se
    // espera a que terminen (lo que traen se reescribe al instalarlo).
    for (const ModelJob& job : model_jobs_) waitModelJob(job);
    // (Los sets de material son de todos los frames: los frames en vuelo.)
    if (replaceWaitsWholeGpu()) {
        device_.waitIdle();
    } else {
        waitFramesInFlight();
    }
    applied_texture_filtering_ = wanted;
    if (skinned_pass_.setTextureFiltering(device_, wanted)) {
        writeCloseDetailDescriptors();
        for (std::uint32_t i = 0; i < skinned_models_.size(); ++i) {
            bindRenderTextures(i);  // primero: las vistas de los Render Textures al dia
            skinned_models_[i].refreshSampler(device_, skinned_pass_);
        }
    }
    terrain_pass_.setTextureFiltering(wanted);
    foliage_pass_.setTextureFiltering(wanted);
    water_pass_.setTextureFiltering(wanted);
    voxel_pass_.setTextureFiltering(wanted);
    // Los efectos del VFX Graph y los decals: antes sin anisotropico ni la
    // compensacion del escalado (al 58 %, un mip mas bajo: blandos).
    vfx_pass_.setTextureFiltering(wanted);
    if (*decal_sampler_) {
        vk::SamplerCreateInfo sampler_info{};
        sampler_info.magFilter = vk::Filter::eLinear;
        sampler_info.minFilter = vk::Filter::eLinear;
        sampler_info.mipmapMode = vk::SamplerMipmapMode::eLinear;
        sampler_info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
        sampler_info.maxLod = VK_LOD_CLAMP_NONE;
        gfx::applyTextureFiltering(sampler_info, device_.physicalDevice(), wanted);
        decal_sampler_ = vk::raii::Sampler(device_.handle(), sampler_info);
        writeDecalTextureDescriptors();
    }
    std::cout << "[Vulkan] Filtrado de texturas: anisotropico " << wanted.anisotropy << "x (maximo de la GPU "
              << maxTextureAnisotropy() << "x), sesgo de mips " << wanted.lod_bias << "\n";
}

// Los ajustes en uso: los del usuario con la resolucion interna que pida el
// presupuesto (con FSR 1 si el usuario no tenia escalador).
void VulkanRenderer::applyEffectiveGraphics() {
    if (psx()) {
        // Ni escalador ni presupuesto de resolucion: la imagen virtual. El sesgo
        // de mips se queda como estaba (otro sesgo es rehacer los samplers, y al
        // volver haria falta el de antes).
        xr_forced_taa_ = false;
        rr_budget_scale_ = 1.0f;
        applied_budget_scale_ = budget_.renderScale();
        installGraphics(psxGraphics());
        return;
    }
    GraphicsSettings settings = user_graphics_;
    // VR con una camara por ojo: FSR 3 y DLSS guardan la historia de una sola
    // vista (mezclarian los ojos); el TAA del motor la lleva por ojo.
    xr_forced_taa_ = ((xr_output_extent_.width > 0 && xr_.stereo()) || stereo_emulation_) &&
                     (settings.upscaler == Upscaler::Fsr3 || settings.upscaler == Upscaler::Dlss);
    if (xr_forced_taa_) settings.upscaler = Upscaler::Taa;
    // VR (el casco en marcha): los presets de escritorio (Baja 50 %, Media
    // 58 %, Alta 67 %) no bajan los ojos; manda vr_render_scale (1 = la
    // resolucion que recomienda el casco). Y siempre con antialiasing: el FXAA
    // y la nitidez solo se aplican a la ventana (despues de copiar el ojo al
    // casco), asi que sin escalador el ojo no tenia ninguno. El TAA del motor
    // (con RCAS) lleva la historia por ojo; FSR 1 solo si el usuario lo eligio
    // (espacial y sin jitter: escala una imagen con dientes de sierra).
    const bool xr_eyes = xr_output_extent_.width > 0 && xr_output_extent_.height > 0;
    if (xr_eyes) {
        // Movil (GPU de telefono / casco autonomo): el preset sigue siendo el
        // techo, no se dibuja mas que en la pantalla.
        const float preset_cap = mobile_level_ >= 0 ? renderScale(settings) : 1.0f;
        const float vr_scale = std::min(std::isfinite(user_graphics_.vr_render_scale)
                                            ? std::clamp(user_graphics_.vr_render_scale, 0.5f, 1.0f)
                                            : 1.0f,
                                        preset_cap);
        if (settings.upscaler != Upscaler::Fsr1) settings.upscaler = Upscaler::Taa;
        settings.quality = vr_scale >= 0.999f ? UpscaleQuality::Native : UpscaleQuality::Custom;
        settings.custom_scale = vr_scale;
    }
    // Path tracing en tiempo real: el ruido lo quita Ray Reconstruction, que va
    // en el sitio de DLSS. Con otro escalador (o ninguno) se usa igual, a la
    // resolucion interna que tuviera.
    const bool ray_reconstruction = pathTracingRealtimeWanted() && !game_unlit_ && !xr_eyes && !xr_forced_taa_;
    if (ray_reconstruction && settings.upscaler != Upscaler::Dlss) {
        if (settings.upscaler == Upscaler::Off) settings.quality = UpscaleQuality::Native;
        settings.upscaler = Upscaler::Dlss;
    }
    // UNLIT: sin escaladores temporales (TAA, FSR 3, DLSS: historia, jitter y pasadas a la resolucion de
    // pantalla). FSR 1 (espacial) si se escala; a resolucion nativa ninguno (queda el FXAA, si esta encendido).
    if (game_unlit_ && !xr_eyes && settings.upscaler != Upscaler::Off && settings.upscaler != Upscaler::Fsr1) {
        settings.upscaler = renderScale(settings) < 0.999f ? Upscaler::Fsr1 : Upscaler::Off;
    }
    const float base_scale = renderScale(settings);
    // Suelo de la resolucion interna (renderScaleFloor): el presupuesto no la
    // baja de max(540, la mitad de la salida) encima del escalado del preset.
    // La VR y el movil tienen sus propios topes.
    floor_base_scale_ = base_scale;
    floor_exempt_ = xr_eyes || mobile_level_ >= 0;
    updateRenderScaleFloor();
    // Escala y escalador sin el presupuesto: los del sesgo de mips.
    float mip_scale = base_scale;
    Upscaler mip_upscaler = settings.upscaler;
    // Con Ray Reconstruction, por escalones y sin volver a subir: rehacerla es
    // un tiron, y al subir se pasaria otra vez del objetivo.
    applied_budget_scale_ = budget_.renderScale();
    float budget_scale = applied_budget_scale_;
    if (ray_reconstruction) {
        rr_budget_scale_ = std::min(rr_budget_scale_, rayReconstructionScale(base_scale, applied_budget_scale_));
        budget_scale = rr_budget_scale_;
    } else {
        rr_budget_scale_ = 1.0f;
    }
    if (budget_scale < 0.999f) {
        const float scale = base_scale * budget_scale;
        if (settings.upscaler == Upscaler::Off) settings.upscaler = Upscaler::Fsr1;
        settings.quality = UpscaleQuality::Custom;
        settings.custom_scale = std::clamp(scale, 0.25f, 1.0f);
    }
    // VR: el ojo del casco (2528x2704 en Quest 3) son 3,3 veces los pixeles de
    // 1080p y cada destino (G-buffer, GI, reflejos, historias por ojo) va a ese
    // tamano: con 8 GB el ojo entero no cabia (ErrorOutOfDeviceMemory al subir
    // las texturas). Tope segun la VRAM (vrVramScaleCap): antes 1,5 veces
    // 1080p con cualquier GPU de menos de 12 GB (0.67 en Quest 3); ahora
    // crece con la memoria (8 GB: 0.87) y desde 12 GB no hay tope.
    float vram_cap = 1.0f;
    if (xr_eyes) {
        vram_cap = vrVramScaleCap(hardware_.vram_mb, xr_output_extent_.width, xr_output_extent_.height);
        if (renderScale(settings) > vram_cap + 0.001f) {
            if (settings.upscaler == Upscaler::Off) settings.upscaler = Upscaler::Taa;
            settings.quality = UpscaleQuality::Custom;
            settings.custom_scale = std::clamp(vram_cap, 0.25f, 1.0f);
        }
        if (mip_scale > vram_cap + 0.001f) {
            mip_scale = std::clamp(vram_cap, 0.25f, 1.0f);
            if (mip_upscaler == Upscaler::Off) mip_upscaler = Upscaler::Taa;
        }
    } else if (mobile_level_ < 0) {
        // Escritorio: tope por la VRAM con ventanas enormes (desktopVramScaleCap),
        // escalado con FSR 1 como el presupuesto.
        const vk::Extent2D output = outputExtent();
        vram_cap = desktopVramScaleCap(hardware_.vram_mb, output.width, output.height);
        if (renderScale(settings) > vram_cap + 0.001f) {
            if (settings.upscaler == Upscaler::Off) settings.upscaler = Upscaler::Fsr1;
            settings.quality = UpscaleQuality::Custom;
            settings.custom_scale = std::clamp(vram_cap, 0.25f, 1.0f);
        }
        if (mip_scale > vram_cap + 0.001f) {
            mip_scale = std::clamp(vram_cap, 0.25f, 1.0f);
            if (mip_upscaler == Upscaler::Off) mip_upscaler = Upscaler::Fsr1;
        }
    }
    // Solo cambia con los ajustes, la VR o la VRAM, no con cada paso del
    // presupuesto (desiredTextureFiltering): ahi no se rehacen los samplers.
    mip_bias_scale_ = mip_scale;
    mip_bias_upscaler_ = mip_upscaler;
    if (desiredTextureFiltering() != applied_texture_filtering_) texture_filtering_dirty_ = true;
    if (settings == graphics_) return;
    if (xr_eyes) {
        // Lo que de verdad se dibuja por ojo (y por que), para no adivinar
        // por que el casco se ve con menos resolucion.
        const float s = renderScale(settings);
        std::cout << "[VR] Ojo " << std::lround(xr_output_extent_.width * s) << "x"
                  << std::lround(xr_output_extent_.height * s) << " de " << xr_output_extent_.width << "x"
                  << xr_output_extent_.height << " (escala " << s << ": VR " << base_scale << ", presupuesto "
                  << budget_scale << ", tope VRAM " << vram_cap << "), "
                  << (settings.upscaler == Upscaler::Fsr1 ? "FSR 1" : "TAA por ojo") << "\n";
    } else if (vram_cap < 0.999f) {
        const vk::Extent2D output = outputExtent();
        std::cout << "[Vulkan] Tope de VRAM: " << output.width << "x" << output.height << " se dibuja como mucho al "
                  << std::lround(vram_cap * 100.0f) << " % (" << hardware_.vram_mb << " MB de VRAM)\n";
    }
    installGraphics(settings);
}

// Los ajustes en uso pasan a ser estos: se rehace lo que dependa de los que
// cambian.
void VulkanRenderer::installGraphics(const GraphicsSettings& settings) {
    if (settings == graphics_) return;
    const bool vsync_changed = settings.vsync != graphics_.vsync;
    const bool rebuild = renderScale(settings) != renderScale(graphics_) || settings.upscaler != graphics_.upscaler ||
                         settings.quality != graphics_.quality;
    graphics_ = settings;
    swapchain_.setVsync(settings.vsync);
    // Salida HDR o Reflex distintos: la swapchain se rehace (como el vsync).
    if (prepareSwapchainOutput()) settings_dirty_ = true;
    taa_history_valid_ = false;
    xr_eye1_.taa_valid = false;
    jitter_index_ = 0;
    // Destinos de otro tamano (o el post-proceso lee otra imagen): se rehacen
    // al empezar el frame siguiente (applyPendingResize). La swapchain solo
    // con otro vsync: rehacerla en cada paso del presupuesto adaptativo daba
    // tirones (y con FSR 3 / DLSS, que ademas rehacian su contexto, mas lag).
    if (vsync_changed) settings_dirty_ = true;
    if (rebuild) targets_dirty_ = true;
}

void VulkanRenderer::updateRenderScaleFloor() {
    // Movil: el presupuesto no baja de 300 lineas internas (antes llegaba a
    // 288x180 en una tablet: todo borroso).
    if (mobile_level_ >= 0 && xr_output_extent_.width == 0) {
        const float lines = static_cast<float>(outputExtent().height) * std::max(floor_base_scale_, 0.01f);
        budget_.setRenderScaleFloor(std::clamp(300.0f / std::max(lines, 1.0f), 0.0f, 1.0f), /*hard=*/true);
        return;
    }
    budget_.setRenderScaleFloor(floor_exempt_ ? 0.0f : renderScaleFloor(outputExtent().height, floor_base_scale_));
    budget_.setTemporalUpscaler(!xr_.running() &&
                                (graphics_.upscaler == Upscaler::Dlss || graphics_.upscaler == Upscaler::Fsr3 ||
                                 graphics_.upscaler == Upscaler::Taa));
}

void VulkanRenderer::updateRenderScaleStart() {
    // Si el preset ya dibuja por debajo del 90 %, el presupuesto no baja la
    // resolucion de salida (eran dos reducciones encima: FSR 1 Calidad en un
    // PC Bajo arrancaba al 45 %, 862x453); si no llega a los FPS, la baja el.
    // El movil ya empieza en 0 (setMobileProfile); en VR manda el perfil (el
    // preset de escritorio no escala los ojos).
    std::uint8_t wanted = startLevelsFor(hardware_.tier)[static_cast<std::size_t>(Lever::RenderScale)];
    if (mobile_level_ >= 0) wanted = 0;
    else if (!xr_.running()) wanted = renderScaleStartLevel(hardware_.tier, renderScale(user_graphics_));
    if (budget_.startLevel(Lever::RenderScale) != wanted) budget_.setStartLevel(Lever::RenderScale, wanted);
    // LOD (F2-8): en escritorio la gama ya lo baja (lodScaleFor) y la palanca
    // arranca en 0 (si no, contaba dos veces). El movil y la VR siguen como
    // antes: sin el sesgo y con Lod 1 al arrancar en Bajo y Medio.
    const bool low_or_medium = hardware_.tier == HardwareTier::Low || hardware_.tier == HardwareTier::Medium;
    const std::uint8_t lod_start = !tierBiasActive() && low_or_medium ? 1 : 0;
    if (budget_.startLevel(Lever::Lod) != lod_start) budget_.setStartLevel(Lever::Lod, lod_start);
    // Movil: los efectos los decide su perfil (mobilePost y la calidad de la
    // compilacion); el presupuesto empieza donde siempre, sin lo que el
    // arranque Bajo de escritorio baja ademas (SSAO, reflejos, desenfoques y
    // nubes). PlayerMain llama a setGraphicsSettings tras setMobileProfile.
    if (mobile_level_ >= 0) {
        for (const Lever lever : {Lever::Ssao, Lever::Reflections, Lever::CameraFx, Lever::Clouds, Lever::Fire}) {
            if (budget_.startLevel(lever) != 0) budget_.setStartLevel(lever, 0);
        }
    }
}

void VulkanRenderer::createRenderTargets() {
    // La escena se dibuja a la resolucion interna; lo que va despues del
    // escalado (bloom, composicion, gizmos, vistas), a la de salida.
    const vk::Extent2D extent = render_extent_;
    const vk::Extent2D output = outputExtent();
    const vk::ImageUsageFlags target_usage =
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;

    // (Origen de copia: el vidrio lee una copia sin si mismo, glass_source_.)
    // Storage: el path tracing escribe en ella (path_trace.comp).
    scene_color_.create(device_, extent, kHdrFormat,
                        target_usage | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eStorage,
                        vk::ImageAspectFlagBits::eColor);
    // Hasta 1/64 del lado: los reflejos mas borrosos del agua no piden mas.
    const std::uint32_t glass_mips =
        device_.compatMode() ? 1u : std::min<std::uint32_t>(7u, std::bit_width(std::max(extent.width, extent.height)));
    glass_source_.create(device_, extent, kHdrFormat,
                         vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                             vk::ImageUsageFlagBits::eTransferSrc |
                             (device_.conditionalRenderingSupported() ? vk::ImageUsageFlagBits::eStorage : vk::ImageUsageFlags{}),
                         vk::ImageAspectFlagBits::eColor, 1, vk::Format::eUndefined, nullptr, glass_mips);
    // Profundidad propia del agua (copia de la de la escena + las olas).
    water_depth_.create(device_, extent, device_.depthFormat(),
                        vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eTransferDst |
                            vk::ImageUsageFlagBits::eSampled,
                        vk::ImageAspectFlagBits::eDepth);
    // Que tengan un layout valido aunque el primer frame no tenga vidrio. La
    // imagen HDR tambien: SSGI y SSR la tienen enlazada como color del frame
    // anterior y el primer frame tras crearla (abrir un proyecto, cambiar el
    // tamano de la vista, un Render Texture) aun no se escribio.
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        pipelineBarrier(cmd, colorBarrier(*scene_color_.handle(), vk::ImageLayout::eUndefined,
                                          vk::ImageLayout::eShaderReadOnlyOptimal,
                                          vk::PipelineStageFlagBits2::eTopOfPipe,
                                          vk::AccessFlagBits2::eNone,
                                          vk::PipelineStageFlagBits2::eFragmentShader,
                                          vk::AccessFlagBits2::eShaderSampledRead));
        vk::ImageMemoryBarrier2 glass_barrier =
            colorBarrier(*glass_source_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eShaderReadOnlyOptimal,
                         vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                         vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead);
        glass_barrier.subresourceRange.levelCount = glass_source_.mips();
        pipelineBarrier(cmd, glass_barrier);
    });
    ldr_color_.create(device_, output, kLdrFormat, target_usage | vk::ImageUsageFlagBits::eTransferSrc,
                      vk::ImageAspectFlagBits::eColor);
    // Mascara del contorno de seleccion (R = silueta, G = visible). Se deja
    // como textura desde el principio: el set del contorno la referencia.
    outline_mask_.create(device_, output, SkinnedPass::kOutlineMaskFormat, target_usage,
                         vk::ImageAspectFlagBits::eColor);
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        pipelineBarrier(cmd, colorBarrier(*outline_mask_.handle(), vk::ImageLayout::eUndefined,
                                          vk::ImageLayout::eShaderReadOnlyOptimal,
                                          vk::PipelineStageFlagBits2::eTopOfPipe,
                                          vk::AccessFlagBits2::eNone,
                                          vk::PipelineStageFlagBits2::eFragmentShader,
                                          vk::AccessFlagBits2::eShaderSampledRead));
    });
    ssao_image_.create(device_, extent, ssaoFormat(), target_usage,
                       vk::ImageAspectFlagBits::eColor);
    // Vistas del editor: copias del resultado (texturas de ImGui). Se dejan
    // como textura desde el principio (una vista que aun no se dibujo).
    for (VulkanImage& image : view_images_) {
        image.create(device_, output, kLdrFormat,
                     vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                     vk::ImageAspectFlagBits::eColor);
        device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
            pipelineBarrier(cmd, colorBarrier(*image.handle(), vk::ImageLayout::eUndefined,
                                              vk::ImageLayout::eShaderReadOnlyOptimal,
                                              vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                              vk::PipelineStageFlagBits2::eFragmentShader,
                                              vk::AccessFlagBits2::eShaderSampledRead));
        });
    }
    // Picking por ID: se dibuja un pixel y se copia a un buffer de lectura.
    pick_ids_.create(device_, extent, SkinnedPass::kPickFormat,
                     vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                     vk::ImageAspectFlagBits::eColor);
    if (pick_buffers_.empty()) {
        pick_buffers_.resize(kMaxFramesInFlight);
        for (VulkanBuffer& buffer : pick_buffers_) {
            buffer.create(device_, sizeof(std::uint32_t), vk::BufferUsageFlagBits::eTransferDst,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        }
    }
    pick_in_flight_.fill(false);  // tamano nuevo: los picks en vuelo ya no valen

    for (std::uint32_t level = 0; level < kBloomLevels; ++level) {
        bloom_levels_[level].create(device_, bloomLevelExtent(output, level), kHdrFormat,
                                    target_usage, vk::ImageAspectFlagBits::eColor);
    }

    // Los rayos son un desenfoque muy amplio: media resolucion basta.
    light_shafts_.create(device_, bloomLevelExtent(output, 0), kHdrFormat, target_usage,
                         vk::ImageAspectFlagBits::eColor);
    light_shafts_ready_ = false;
    // Distorsion de las particulas: a la resolucion interna (como la escena).
    distortion_.create(device_, extent, ParticlePass::kDistortionFormat, target_usage,
                       vk::ImageAspectFlagBits::eColor);
    distortion_dirty_ = true;  // recien creada: sin layout ni contenido
    bloom_ready_ = false;
    camera_fx_source_.create(device_, output, kHdrFormat,
                             vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                             vk::ImageAspectFlagBits::eColor);
    // Un cuadro por radio maximo de desenfoque (la mitad de kDofWidest del
    // alto), y nunca mas estrecho que el: mirar los vecinos basta.
    const float dof_rows = 2.0f / kDofWidest;
    const float dof_columns = dof_rows * static_cast<float>(output.width) / static_cast<float>(std::max(output.height, 1u));
    dof_tiles_.create(device_, vk::Extent2D{std::max(static_cast<std::uint32_t>(dof_columns), 1u),
                                            static_cast<std::uint32_t>(dof_rows + 0.5f)},
                      vk::Format::eR16Sfloat, target_usage, vk::ImageAspectFlagBits::eColor);
    dof_tiles_ready_ = false;

    // Los reflejos del suelo tienen que ser nitidos: resolucion completa.
    // (Storage: con trazado de rayos las escribe un compute shader.)
    ssr_raw_.create(device_, extent, kHdrFormat,
                    target_usage | vk::ImageUsageFlagBits::eStorage,
                    vk::ImageAspectFlagBits::eColor);
    // (Storage: con trazado de rayos la escribe la ultima pasada de su filtro.)
    ssr_image_.create(device_, extent, kHdrFormat,
                      target_usage | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eStorage,
                      vk::ImageAspectFlagBits::eColor);
    ssr_zeroed_ = false;
    // Las piramides del SSR (y la historia HDR que tambien leen la GI y los
    // rayos), del tamano del G-buffer nuevo. La primera vez aun no existen
    // sus pipelines: las crea la inicializacion despues.
    ssr_pyramids_.resize(device_, gbuffer_.depth());
    scene_history_mips_ = false;

    // Sombras por rayos (sol y luces locales): resolucion completa (bordes
    // nitidos). Sin trazado no se usan: 1 x 1 (antes ~30 MB a 1440p siempre).
    rt_targets_key_ = rayTargetsKey();
    createGlassTargets();
    const vk::Extent2D rt_extent = (rt_targets_key_ & 1u) != 0 ? extent : vk::Extent2D{1, 1};
    rt_shadow_mask_.create(device_, rt_extent, vk::Format::eR16G16B16A16Sfloat,
                           vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eStorage,
                           vk::ImageAspectFlagBits::eColor);
    // Su filtro temporal y el de los reflejos por rayos (mismo tamano: 1 x 1
    // sin trazado). Todas viven en General y empiezan a cero.
    const vk::ImageUsageFlags rt_filter_usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                                                vk::ImageUsageFlagBits::eTransferSrc |
                                                vk::ImageUsageFlagBits::eTransferDst;
    rt_shadow_accum_.create(device_, rt_extent, vk::Format::eR16G16B16A16Uint, rt_filter_usage,
                            vk::ImageAspectFlagBits::eColor);
    rt_shadow_history_.create(device_, rt_extent, vk::Format::eR16G16B16A16Uint, rt_filter_usage,
                              vk::ImageAspectFlagBits::eColor);
    // Profundidad lineal de la historia (R32F: storage sin formatos extendidos)
    // y radio del filtro de la penumbra por luz.
    rt_shadow_depth_history_.create(device_, rt_extent, vk::Format::eR32Sfloat, rt_filter_usage,
                                    vk::ImageAspectFlagBits::eColor);
    rt_shadow_penumbra_.create(device_, rt_extent, vk::Format::eR8G8B8A8Unorm, rt_filter_usage,
                               vk::ImageAspectFlagBits::eColor);
    for (VulkanImage* image : {&rt_reflection_temporal_, &rt_reflection_moments_, &rt_reflection_history_,
                               &rt_reflection_moments_history_, &rt_reflection_filter_, &rt_reflection_aux_}) {
        image->create(device_, rt_extent, kHdrFormat, rt_filter_usage, vk::ImageAspectFlagBits::eColor);
    }
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        std::vector<vk::ImageMemoryBarrier2> barriers = {
            colorBarrier(*rt_shadow_mask_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eShaderReadOnlyOptimal,
                         vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                         vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead)};
        const std::array<const VulkanImage*, 10> general = {
            &rt_shadow_accum_,       &rt_shadow_history_,     &rt_shadow_depth_history_,       &rt_shadow_penumbra_,
            &rt_reflection_temporal_, &rt_reflection_moments_, &rt_reflection_history_, &rt_reflection_moments_history_,
            &rt_reflection_filter_,  &rt_reflection_aux_};
        for (const VulkanImage* image : general) {
            barriers.push_back(colorBarrier(*image->handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                                            vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                            vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite));
        }
        pipelineBarrier(cmd, barriers);
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        for (const VulkanImage* image : general) {
            if (image == &rt_shadow_accum_ || image == &rt_shadow_history_) {
                cmd.clearColorImage(*image->handle(), vk::ImageLayout::eGeneral,
                                    vk::ClearColorValue{std::array<std::uint32_t, 4>{0u, 0u, 0u, 0u}}, range);
            } else {
                cmd.clearColorImage(*image->handle(), vk::ImageLayout::eGeneral, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f},
                                    range);
            }
        }
        // Lo que lee la iluminacion (la mascara acumulada) desde el primer frame.
        memoryBarrier(cmd, vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                      vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageRead);
    });
    rt_shadow_history_valid_ = false;
    rt_reflection_history_valid_ = false;

    // El hueco de la luz volumetrica en 2D de antes (water.frag lo declara):
    // un texel sin luz y con transmitancia 1. El aire va en air_volume_.
    volumetric_image_.create(device_, vk::Extent2D{1, 1}, kHdrFormat,
                             vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                             vk::ImageAspectFlagBits::eColor);
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        pipelineBarrier(cmd, colorBarrier(*volumetric_image_.handle(), vk::ImageLayout::eUndefined,
                                          vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eTopOfPipe,
                                          vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eTransfer,
                                          vk::AccessFlagBits2::eTransferWrite));
        cmd.clearColorImage(*volumetric_image_.handle(), vk::ImageLayout::eTransferDstOptimal,
                            vk::ClearColorValue{0.0f, 0.0f, 0.0f, 1.0f},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
        pipelineBarrier(cmd, colorBarrier(*volumetric_image_.handle(), vk::ImageLayout::eTransferDstOptimal,
                                          vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eTransfer,
                                          vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                                          vk::AccessFlagBits2::eShaderSampledRead));
    });

    // Las nubes, a media resolucion.
    clouds_.resize(device_, bloomLevelExtent(extent, 0));

    // Suma de caminos del path tracing (resolucion interna completa, 16 bytes
    // por pixel: solo con el path tracing encendido).
    if (device_.rayTracingSupported()) {
        const vk::Extent2D path_extent = (rt_targets_key_ & 2u) != 0 ? extent : vk::Extent2D{1, 1};
        path_tracing_accumulation_.create(device_, path_extent, vk::Format::eR32G32B32A32Sfloat,
                                          vk::ImageUsageFlagBits::eStorage, vk::ImageAspectFlagBits::eColor);
        path_tracing_layout_ready_ = false;
        path_tracing_reset_ = true;
        // Guias de Ray Reconstruction (path tracing en tiempo real): a la
        // resolucion interna, solo con ese modo. Se escriben enteras cada frame.
        const vk::Extent2D guide_extent = (rt_targets_key_ & 4u) != 0 ? extent : vk::Extent2D{1, 1};
        for (VulkanImage* image : {&rr_diffuse_albedo_, &rr_specular_albedo_, &rr_normal_roughness_}) {
            image->create(device_, guide_extent, kHdrFormat,
                          vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
                          vk::ImageAspectFlagBits::eColor);
        }
    }

    // La luz rebotada es de baja frecuencia: media resolucion.
    // (Origen de copia: con la GI horneada -sondas y/o lightmaps- sin sondas
    // dinamicas se copia tal cual a gi_image_, sin el filtro SVGF.)
    gi_raw_.create(device_, bloomLevelExtent(extent, 0), kHdrFormat,
                   target_usage | vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eTransferSrc,
                   vk::ImageAspectFlagBits::eColor);
    // Las del filtro SVGF: storage (compute) y copia, siempre en General.
    {
        const vk::ImageUsageFlags filter_usage =
            vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
            vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst;
        const vk::Extent2D half = bloomLevelExtent(extent, 0);
        std::vector<VulkanImage*> filter_images = {&gi_image_,   &gi_history_, &gi_temporal_,
                                                   &gi_variance_, &gi_moments_,
                                                   &gi_moments_history_};
        for (std::uint32_t i = 0; i < 2; ++i) {
            filter_images.push_back(&gi_filter_[i]);
            filter_images.push_back(&gi_filter_variance_[i]);
        }
        for (VulkanImage* image : filter_images) {
            image->create(device_, half, kHdrFormat, filter_usage,
                          vk::ImageAspectFlagBits::eColor);
        }
        // (Con las demas desde aqui: layout General y a cero.)
        gi_guide_.create(device_, half, vk::Format::eR16G16B16A16Uint,
                         vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                             vk::ImageUsageFlagBits::eTransferDst,
                         vk::ImageAspectFlagBits::eColor);
        filter_images.push_back(&gi_guide_);
        device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
            std::vector<vk::ImageMemoryBarrier2> to_general;
            for (VulkanImage* image : filter_images) {
                to_general.push_back(colorBarrier(
                    *image->handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                    vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                    vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite));
            }
            pipelineBarrier(cmd, to_general);
            for (VulkanImage* image : filter_images) {
                cmd.clearColorImage(*image->handle(), vk::ImageLayout::eGeneral,
                                    vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f},
                                    vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0,
                                                              1, 0, 1});
            }
        });
    }
    gi_filter_history_valid_ = false;

    // Caras de la sonda de reflexion: se dibujan a pantalla completa y se
    // copia el cuadrado central.
    probe_capture_.create(device_, extent, kHdrFormat,
                          vk::ImageUsageFlagBits::eColorAttachment |
                              vk::ImageUsageFlagBits::eTransferSrc,
                          vk::ImageAspectFlagBits::eColor);

    // Piramide Hi-Z del culling, del tamano del depth buffer.
    gpu_culling_.resize(device_, gbuffer_.depth());
    hiz_ready_ = false;

    // --- Escalado (a la resolucion de pantalla) ---
    // Destino de copia: NGX (DLSS) hace vkCmdClearColorImage sobre ella al
    // evaluar; sin ese uso, la capa de validacion lo marca en cada frame.
    upscale_target_.create(device_, output, kHdrFormat,
                           target_usage | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst |
                               vk::ImageUsageFlagBits::eStorage,
                           vk::ImageAspectFlagBits::eColor);
    upscaler_motion_.create(device_, render_extent_, GBuffer::kVelocityFormat,
                            vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
                            vk::ImageAspectFlagBits::eColor);
    upscaler_reactive_.create(device_, render_extent_, kReactiveFormat,
                              vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled,
                              vk::ImageAspectFlagBits::eColor);
    // Origen de copia: el motion blur y la profundidad de campo la copian.
    upscaled_color_.create(device_, output, kHdrFormat, target_usage | vk::ImageUsageFlagBits::eTransferSrc,
                           vk::ImageAspectFlagBits::eColor);
    early_ldr_.create(device_, scene_color_.extent(), kLdrFormat, target_usage, vk::ImageAspectFlagBits::eColor);
    early_upscaled_.create(device_, output, kLdrFormat, target_usage, vk::ImageAspectFlagBits::eColor);
    // FSR 3 / DLSS con los tamanos nuevos (solo se rehacen si hace falta).
    configureVendorUpscaler();
    taa_history_.create(device_, output, kHdrFormat,
                        vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                        vk::ImageAspectFlagBits::eColor);
    output_depth_.create(device_, output, gbuffer_.depthFormat(),
                         vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eTransferDst,
                         vk::ImageAspectFlagBits::eDepth);
    const vk::FormatFeatureFlags depth_features =
        device_.physicalDevice().getFormatProperties(gbuffer_.depthFormat()).optimalTilingFeatures;
    output_depth_blit_ = (depth_features & vk::FormatFeatureFlagBits::eBlitSrc) &&
                         (depth_features & vk::FormatFeatureFlagBits::eBlitDst);
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        pipelineBarrier(cmd, {colorBarrier(*taa_history_.handle(), vk::ImageLayout::eUndefined,
                                           vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead),
                              colorBarrier(*upscaled_color_.handle(), vk::ImageLayout::eUndefined,
                                           vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead),
                              colorBarrier(*early_ldr_.handle(), vk::ImageLayout::eUndefined,
                                           vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead),
                              colorBarrier(*early_upscaled_.handle(), vk::ImageLayout::eUndefined,
                                           vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead),
                              colorBarrier(*upscale_target_.handle(), vk::ImageLayout::eUndefined,
                                           vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead)});
    });
    taa_history_valid_ = false;
    // Nombres de los destinos principales para RenderDoc, Nsight y los
    // mensajes de la validacion (sin la validacion no hace nada).
    if (device_.debugLabelsEnabled()) {
        const std::pair<const VulkanImage*, const char*> named[] = {
            {&scene_color_, "SceneColor"},
            {&glass_source_, "GlassSource"},
            {&water_depth_, "WaterDepth"},
            {&ldr_color_, "LdrColor"},
            {&outline_mask_, "OutlineMask"},
            {&ssao_image_, "Ssao"},
            {&pick_ids_, "PickIds"},
            {&light_shafts_, "LightShafts"},
            {&camera_fx_source_, "CameraFxSource"},
            {&dof_tiles_, "DofTiles"},
            {&ssr_raw_, "SsrRaw"},
            {&ssr_image_, "Ssr"},
            {&rt_shadow_mask_, "RtShadowMask"},
            {&rt_shadow_accum_, "RtShadowAccum"},
            {&rt_shadow_history_, "RtShadowHistory"},
            {&rt_shadow_depth_history_, "RtShadowDepthHistory"},
            {&rt_shadow_penumbra_, "RtShadowPenumbra"},
            {&rt_reflection_aux_, "RtReflectionAux"},
            {&rt_reflection_temporal_, "RtReflectionTemporal"},
            {&rt_reflection_history_, "RtReflectionHistory"},
            {&volumetric_image_, "Volumetric"},
            {&path_tracing_accumulation_, "PathTracingAccum"},
            {&rr_diffuse_albedo_, "RrDiffuseAlbedo"},
            {&rr_specular_albedo_, "RrSpecularAlbedo"},
            {&rr_normal_roughness_, "RrNormalRoughness"},
            {&gi_raw_, "GiRaw"},
            {&gi_image_, "Gi"},
            {&gi_guide_, "GiGuide"},
            {&gi_history_, "GiHistory"},
            {&probe_capture_, "ProbeCapture"},
            {&upscale_target_, "UpscaleTarget"},
            {&upscaler_motion_, "UpscalerMotion"},
            {&upscaler_reactive_, "UpscalerReactive"},
            {&upscaled_color_, "UpscaledColor"},
            {&early_ldr_, "EarlyLdr"},
            {&early_upscaled_, "EarlyUpscaled"},
            {&taa_history_, "TaaHistory"},
            {&output_depth_, "OutputDepth"},
        };
        for (const auto& [image, name] : named) image->setName(device_, name);
        for (std::uint32_t level = 0; level < kBloomLevels; ++level) {
            bloom_levels_[level].setName(device_, ("Bloom[" + std::to_string(level) + "]").c_str());
        }
    }
    createXrEyeTargets(extent, output);
    std::cout << "[Vulkan] Resolucion interna " << extent.width << "x" << extent.height << " -> pantalla "
              << output.width << "x" << output.height << "\n";

    // La imagen HDR es nueva: no tiene un frame anterior que reutilizar.
    scene_history_valid_ = false;
}

const vk::raii::CommandBuffer& VulkanRenderer::freshCommands() {
    const vk::raii::CommandBuffer& cmd = command_buffers_[current_frame_];
    cmd.reset();
    parallel_commands_.begin(current_frame_);
    return cmd;
}

void VulkanRenderer::createCommandObjects() {
    parallel_commands_.create(device_);
    vk::CommandPoolCreateInfo pool_info{};
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
    pool_info.queueFamilyIndex = device_.queueFamilies().graphics;

    command_pool_ = vk::raii::CommandPool(device_.handle(), pool_info);

    vk::CommandBufferAllocateInfo alloc_info{};
    alloc_info.commandPool = *command_pool_;
    alloc_info.level = vk::CommandBufferLevel::ePrimary;
    alloc_info.commandBufferCount = kMaxFramesInFlight;

    command_buffers_ = vk::raii::CommandBuffers(device_.handle(), alloc_info);
    // Nombre por frame en vuelo (RenderDoc/Nsight/validacion).
    for (std::size_t i = 0; i < command_buffers_.size(); ++i) {
        device_.setObjectName(*command_buffers_[i], ("Frame" + std::to_string(i)).c_str());
    }
}

void VulkanRenderer::createSyncObjects() {
    const vk::SemaphoreCreateInfo semaphore_info{};
    vk::FenceCreateInfo fence_info{};
    fence_info.flags = vk::FenceCreateFlagBits::eSignaled;

    image_available_.clear();
    in_flight_fences_.clear();
    render_finished_.clear();

    image_available_.reserve(kMaxFramesInFlight);
    in_flight_fences_.reserve(kMaxFramesInFlight);
    for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        image_available_.emplace_back(device_.handle(), semaphore_info);
        in_flight_fences_.emplace_back(device_.handle(), fence_info);
    }

    render_finished_.reserve(swapchain_.imageCount());
    for (std::uint32_t i = 0; i < swapchain_.imageCount(); ++i) {
        render_finished_.emplace_back(device_.handle(), semaphore_info);
    }
}

// -----------------------------------------------------------------------------
// Swapchain
// -----------------------------------------------------------------------------

void VulkanRenderer::clearModels() {
    finishModelJobs();
    clearPsxMeshes();
    device_.waitIdle();
    releaseVirtualModels();
    skinned_models_.clear();
    retired_models_.clear();
    texture_pixel_scale_ = 1.0f;
    texture_hold_ = 0.0f;
    texture_hold_until_ = {};
    model_lod_retry_.clear();
    forgetShadowMemory();

    // Lo que dependia de la escena anterior se rehace: el mapa de lluvia
    // (se dibuja una vez), las cascadas guardadas y las sombras locales.
    rain_map_ready_ = false;
    cascades_valid_ = false;
    local_shadows_.invalidate();
    triangle_count_ = 0;

    // La escena de los rayos se rehace la proxima vez que se use (con el
    // trazado apagado no se construye nada). La vieja era de otros modelos.
    if (ray_tracing_.sceneBuilt()) ray_tracing_.releaseScene();
    rt_scene_dirty_ = true;
    rt_model_edit_pending_ = false;
    rt_changed_models_.clear();
    ray_traced_models_ = 0;
    model_evicted_.clear();
    model_last_seen_.clear();
    model_texels_.clear();
    model_texel_need_.clear();
    glass_rays_wanted_ = false;  // si los nuevos no tienen vidrio ni barniz, sus destinos se sueltan
    coat_rays_wanted_ = false;
    // Las cajas guardadas de los actores eran de estos modelos.
    model_revision_.clear();
    model_material_revision_.clear();
    actor_motion_.clear();
    previous_actor_motion_.clear();
    dropPersistentActors();
}

void VulkanRenderer::uploadModels(const scene::Scene& scene) {
    if (!initialized_) {
        throw std::runtime_error("uploadModels() antes de inicializar el renderizador.");
    }
    const auto upload_start = std::chrono::steady_clock::now();
    ++frame_timings_.uploads;

    clearModels();
    skinned_models_.reserve(scene.models().size());
    // Cada modelo en su lote, sin esperar uno a uno: se envian todos y se
    // espera al final (la GPU copia mientras la CPU prepara el siguiente).
    for (const auto& model : scene.models()) {
        const SkinnedModel& fresh = skinned_models_.emplace_back();
        skinned_models_.back().create(device_, *model, skinned_pass_, 0, false);
        const asset::TextureDetail& detail = fresh.textureDetail();
        model_texels_.push_back(ModelTexels{detail.texels, detail.box_min, detail.box_max, model->bones.size() <= 1});
        bindRenderTextures(static_cast<std::uint32_t>(skinned_models_.size() - 1));
        triangle_count_ += model->indices.size() / 3;
    }
    for (const SkinnedModel& model : skinned_models_) model.waitUpload();
    model_evicted_.assign(skinned_models_.size(), false);
    model_last_seen_.assign(skinned_models_.size(), std::chrono::steady_clock::now());
    frame_timings_.upload_ms +=
        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - upload_start).count();
}

void VulkanRenderer::setLoadingBoost(bool on) {
    loading_boost_ = on;
    if (on) {
        // La mitad de los nucleos, entre 3 y 8 (4 en un movil: la memoria).
        const unsigned cores = std::max(2u, std::thread::hardware_concurrency());
#if defined(__ANDROID__)
        constexpr unsigned kCap = 4;
#else
        constexpr unsigned kCap = 8;
#endif
        const unsigned jobs = std::clamp(cores / 2u, 3u, kCap);
        // Mas en la cola que hilos: uno que termina coge el siguiente sin esperar a la
        // proxima sincronizacion (los que esperan turno aun no ocupan memoria).
        max_append_jobs_ = jobs * 4;
        device_.setStreamingThreads(static_cast<int>(jobs));
    } else {
        max_append_jobs_ = 3;
        device_.setStreamingThreads(0);
    }
}

void VulkanRenderer::uploadNewModels(const scene::Scene& scene) {
    if (!initialized_) return;
    // Menos modelos que los subidos: se vacio la escena (se abrio otra). Se
    // suelta lo de antes (sin subir nada: lo nuevo va por los hilos).
    if (skinned_models_.size() > scene.models().size()) clearModels();

    // Lo que ya esta listo entra, en orden (los indices son los de la escena).
    // Listo = el hilo termino Y la GPU copio sus datos: se mira la fence de su
    // lote sin bloquear (antes el hilo esperaba a cada copia).
    for (;;) {
        const auto next = static_cast<std::uint32_t>(skinned_models_.size());
        // Solo base de variantes (A8): entra vacio y fuera de la GPU; el
        // streaming lo sube si alguna instancia llega a dibujarlo.
        if (next < scene.models().size() && scene.variantBaseOnly(next) && !modelJobPending(next)) {
            installModel(scene, next, SkinnedModel{}, true);
            model_evicted_[next] = true;
            continue;
        }
        const auto it = std::find_if(model_jobs_.begin(), model_jobs_.end(),
                                     [&](const ModelJob& job) { return job.append && job.index == next; });
        if (it == model_jobs_.end() || !modelJobReady(*it)) {
            break;
        }
        std::unique_ptr<SkinnedModel> fresh = takeModelJob(*it);
        model_jobs_.erase(it);
        // Si fallo, un hueco vacio (no se dibuja) para no frenar a los demas.
        installModel(scene, next, fresh ? std::move(*fresh) : SkinnedModel{}, false);
    }

    // Los siguientes, a los hilos (unos pocos a la vez: cada uno es un modelo
    // entero en memoria). Con streaming de texturas entran con un cuarto de
    // lado (lod 2) y el streaming sube el detalle de lo que se ve grande
    // mientras quede VRAM: subirlo todo a tope llenaba la GPU (una casa con
    // 240 texturas de 4K son 21 GB sin comprimir) y fallaban las subidas. Con
    // VRAM de sobra, lo que se tiene cerca entra ya con los mips que pide (si
    // no, cada cosa nueva aparecia borrosa y se enfocaba despues).
    const std::size_t kMaxAppendJobs = max_append_jobs_;  // 3 (mas con setLoadingBoost)
    const int first_lod = texture_streaming_ ? 2 : 0;
    std::vector<float> first_need;  // de cada modelo desde `first_new`; vacio = aun sin medir
    const auto first_new = static_cast<std::uint32_t>(skinned_models_.size());
    const auto need_of = [&](std::uint32_t model) {
        if (!texture_streaming_ || !vram_relaxed_) return 0.0f;
        if (first_need.empty()) {
            first_need.assign(scene.models().size() - first_new, 0.0f);
            const scene::Camera& camera = scene.camera();
            const float pixels_per_meter = texelPixelsPerMeter(camera);
            for (const scene::Actor& actor : scene.actors()) {
                if (actor.model < first_new || actor.model >= scene.models().size()) continue;
                float& need = first_need[actor.model - first_new];
                need = std::max(need, texelNeed(actor, camera.position(), pixels_per_meter, camera.orthographic()));
            }
        }
        return first_need[model - first_new];
    };
    // (En la pantalla de carga los que ya acabaron no cuentan: entran en orden y,
    // detras de uno grande, tenian parados a todos los hilos.)
    std::size_t in_flight = static_cast<std::size_t>(std::count_if(model_jobs_.begin(), model_jobs_.end(), [&](ModelJob& job) {
        return job.append && !(loading_boost_ && modelJobReady(job));
    }));
    const auto total = static_cast<std::uint32_t>(scene.models().size());
    for (auto i = static_cast<std::uint32_t>(skinned_models_.size()); i < total && in_flight < kMaxAppendJobs; ++i) {
        if (modelJobPending(i) || scene.variantBaseOnly(i)) continue;  // (el base, arriba: sin subir)
        launchModelJob(scene, i, first_lod, false, true, need_of(i));
        ++in_flight;
    }
}

void VulkanRenderer::uploadModel(const scene::Scene& scene, std::uint32_t index) {
    if (!initialized_ || index >= scene.models().size()) return;
    // Un hilo subia este mismo modelo: lo que traiga ya no vale.
    if (modelJobPending(index)) finishModelJobs(index, index + 1);
    // Faltan otros antes que el, o lo subido es de otra escena (se vacio y
    // se empezo otra): todo de nuevo.
    if (index > skinned_models_.size() || skinned_models_.size() > scene.models().size()) {
        uploadModels(scene);
        return;
    }
    // Nuevo y "solo base de variantes" (A8): entra vacio y fuera de la GPU,
    // como en uploadNewModels.
    if (index == skinned_models_.size() && scene.variantBaseOnly(index)) {
        installModel(scene, index, SkinnedModel{}, true);
        model_evicted_[index] = true;
        return;
    }
    const auto upload_start = std::chrono::steady_clock::now();
    ++frame_timings_.uploads;
    SkinnedModel fresh;
    fresh.create(device_, *scene.models()[index], skinned_pass_, upload_texture_lod_);
    installModel(scene, index, std::move(fresh), streaming_restore_);
    frame_timings_.upload_ms +=
        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - upload_start).count();
}

void VulkanRenderer::installModel(const scene::Scene& scene, std::uint32_t index, SkinnedModel fresh, bool restore) {
    if (index > skinned_models_.size()) return;
    // Creado en otro hilo antes de cambiar el filtrado de texturas: sus sets
    // apuntan al sampler de antes (aun no lo usa ningun frame).
    if (fresh.materialSamplerRevision() != 0 && fresh.materialSamplerRevision() != skinned_pass_.samplerRevision()) {
        fresh.refreshSampler(device_, skinned_pass_);
    }
    // Un modelo que la escena de rayos ya tiene y cambia de verdad (edicion o
    // otra tela en su indice, no la vuelta del streaming ni otro detalle de
    // texturas): lo cambia prepareRayTracingScene, solo a el y al poco. Los
    // que no tiene (nuevos, fuera de la GPU al construirla) entran solos en
    // prepareRayTracingScene (addModel) cuando se dibujan, sin rehacerla.
    // Sin escena construida y con el trazado en uso, la pide: el juego la
    // construye en la pantalla de carga, antes que los modelos, se quedaba
    // vacia ("la escena no tiene geometria") y nada volvia a pedirla.
    const bool rt_built = ray_tracing_.sceneBuilt();
    if (rt_built && !restore && ray_tracing_.hasModel(index)) {
        rtModelChanged(index);
    } else if (!rt_built && rayTracingWanted()) {
        // Lo nuevo o cambiado reinicia la espera (rafagas de una carga: una sola
        // construccion); volver a la GPU o cambiar el detalle de las texturas
        // no la alarga (si no, con el streaming la primera escena no llegaba
        // hasta que dejaba de subir texturas, ya jugando).
        if (!restore || !rt_model_edit_pending_) rt_model_edit_time_ = std::chrono::steady_clock::now();
        rt_model_edit_pending_ = true;
    }
    if (model_evicted_.size() < skinned_models_.size()) model_evicted_.resize(skinned_models_.size(), false);
    if (model_last_seen_.size() < skinned_models_.size() + 1) {
        model_last_seen_.resize(skinned_models_.size() + 1, std::chrono::steady_clock::now());
    }
    model_last_seen_[index] = std::chrono::steady_clock::now();
    if (model_texels_.size() <= index) model_texels_.resize(index + 1);
    if (!fresh.submeshes().empty()) {
        const asset::TextureDetail& detail = fresh.textureDetail();
        model_texels_[index] =
            ModelTexels{detail.texels, detail.box_min, detail.box_max, scene.models()[index]->bones.size() <= 1};
    }
    if (index == skinned_models_.size()) {
        skinned_models_.push_back(std::move(fresh));
        model_evicted_.push_back(false);
        bindRenderTextures(index);
    } else {
        model_evicted_[index] = false;
        // Otro detalle o la vuelta a la GPU: los rayos pasan a las texturas nuevas. Lo que
        // cambia de verdad (edicion) lo ven al rehacer la escena, y hasta entonces lo de antes.
        if (restore) ray_tracing_.updateModelTextures(index, skinned_models_[index].textures(), fresh.textures());
        retired_models_.push_back(RetiredModel{std::move(skinned_models_[index]), kMaxFramesInFlight + 1});
        skinned_models_[index] = std::move(fresh);
        bindRenderTextures(index);
    }
    bumpModelRevision(index);  // las cajas guardadas de sus actores ya no valen
    triangles_dirty_ = true;
    // Sombras cacheadas: solo si cambio de verdad (el streaming sube la misma
    // malla; rehacer todas las sombras por eso era otro tiron).
    if (!restore) staticGeometryChanged();
}

bool VulkanRenderer::loadEnvironment(const std::filesystem::path& path) {
    device_.waitIdle();
    if (!environment_.load(device_, path)) {
        return false;
    }
    ibl_probe_.setEnvironment(device_, *environment_.view(), *environment_.sampler());
    updateLightingDescriptors();
    ++environment_generation_;  // otra foto: el IBL se rehace
    return true;
}

void VulkanRenderer::onResize(std::uint32_t width, std::uint32_t height) {
    if (width == window_width_ && height == window_height_) {
        return;
    }
    window_width_ = width;
    window_height_ = height;
    framebuffer_resized_ = true;
}

void VulkanRenderer::releaseSurface() {
    if (!initialized_) return;
    device_.waitIdle();
    swapchain_.recreate(0, 0);  // libera las imagenes y la swapchain
    surface_.shutdown();
    window_width_ = window_height_ = 0;
    framebuffer_resized_ = false;
}

void VulkanRenderer::replaceWindow(NativeWindow window, std::uint32_t width, std::uint32_t height) {
    if (!initialized_ || window == nullptr) return;
    device_.waitIdle();
    swapchain_.recreate(0, 0);
    surface_.shutdown();
    surface_.initialize(instance_, window);
    window_width_ = width;
    window_height_ = height;
    framebuffer_resized_ = true;  // el siguiente frame rehace swapchain y destinos
}

// Los arrays de sombra de focos y puntuales, a tamano completo solo mientras
// hay luces de ese tipo con sombra: crecen al frame siguiente de aparecer una
// y se sueltan tras unos segundos sin ninguna (sin rehacerlos cada vez que
// una luz se apaga un momento).
void VulkanRenderer::requestLocalShadowMaps() {
    bool spots = false;
    bool points = false;
    for (const scene::SpotShadow& spot : local_shadows_.spots()) spots = spots || spot.active;
    for (const scene::PointShadow& point : local_shadows_.points()) points = points || point.active();
    if (spots) spot_shadow_maps_used_frame_ = frame_count_;
    if (points) point_shadow_maps_used_frame_ = frame_count_;
    constexpr std::uint64_t kReleaseFrames = 600;
    const bool keep_spots = spots || (local_shadow_maps_.spotsAllocated() &&
                                      frame_count_ - spot_shadow_maps_used_frame_ < kReleaseFrames);
    const bool keep_points = points || (local_shadow_maps_.pointsAllocated() &&
                                        frame_count_ - point_shadow_maps_used_frame_ < kReleaseFrames);
    if (keep_spots != local_shadow_maps_.spotsAllocated() || keep_points != local_shadow_maps_.pointsAllocated()) {
        want_spot_shadow_maps_ = keep_spots;
        want_point_shadow_maps_ = keep_points;
        local_shadow_maps_dirty_ = true;
    }
}

void VulkanRenderer::applyLocalShadowMaps() {
    local_shadow_maps_dirty_ = false;
    // (Los mapas y los sets de iluminacion y post: los frames en vuelo.)
    if (replaceWaitsWholeGpu()) {
        device_.waitIdle();
    } else {
        waitFramesInFlight();
    }
    local_shadow_maps_.create(device_, want_spot_shadow_maps_, want_point_shadow_maps_);
    // Mapas nuevos: vacios y en layout indefinido; todo se redibuja.
    local_shadow_layout_ready_ = false;
    local_shadows_.invalidate();
    local_static_dirty_ = true;
    updateLightingDescriptors();
    updatePostDescriptors();
}

void VulkanRenderer::applyShadowCache() {
    shadow_cache_dirty_ = false;
    // Sin waitIdle: la cache no la apunta ningun set (solo copias y adjunto de
    // las cascadas), asi que la vieja la sueltan los frames en vuelo que la
    // usan (cola de retirada) y la nueva se crea al lado.
    if (shadow_map_.hasStaticCache()) {
        device_.retireAfterGpu({VulkanDevice::keepAlive(shadow_map_.takeStaticCache())});
    }
    if (want_shadow_cache_) shadow_map_.createStaticCache(device_);
    // Cache nueva (o ninguna): vacia y sin layout; las cascadas se rehacen.
    shadow_cache_valid_ = {};
    shadow_cache_layout_ready_ = false;
    cascades_valid_ = false;
    cascades_clear_ = false;
}

void VulkanRenderer::recreateSwapchain(bool keep_targets) {
    framebuffer_resized_ = false;
    const vk::Extent2D output_before = swapchain_.isValid() ? swapchain_.extent() : vk::Extent2D{};
    const vk::Extent2D render_before = render_extent_;
    const bool hdr_before = swapchain_.hdrActive();

    if (!swapchain_.recreate(window_width_, window_height_)) {
        return;  // Ventana minimizada.
    }

    // El G-buffer tiene el tamano de la swapchain: se rehace con ella, y los
    // descriptores de la pasada de iluminacion apuntan a las nuevas vistas.
    applyEffectiveGraphics();  // otro tamano: otro tope de VRAM
    computeRenderExtent();
    // Otro vsync u otra latencia: con todo del mismo tamano, solo la swapchain. (En HDR
    // la interfaz va a imagenes de su tamano y su formato: entero.)
    keep_targets = keep_targets && !targets_dirty_ && !shadow_map_dirty_ && swapchain_.extent() == output_before &&
                   render_extent_ == render_before && !hdr_before && !swapchain_.hdrActive();
    targets_dirty_ = false;    // (se rehacen ahora)
    if (shadow_map_dirty_) {
        device_.waitIdle();
        // Primero se suelta lo que sobra (DLSS o Ray Reconstruction, segun el
        // modo): con la VRAM justa, el mapa nuevo no cabia mientras tanto, iba a
        // la memoria del PC y alli se quedaba (sus sombras, de 4 a 80 ms).
        if (pathTracingRealtimeWanted()) {
            dlss_.releaseFeature();
        } else {
            dlss_.releaseRayReconstruction();
        }
        shadow_map_.create(device_, desiredShadowResolution(), wantsFarShadowLayer());
        shadow_map_dirty_ = false;
        cascades_valid_ = false;  // el mapa nuevo esta vacio
        far_level_valid_ = {};
        far_layer_ready_ = false;
        shadow_cache_valid_ = {};
        shadow_cache_layout_ready_ = false;
        cascades_clear_ = false;
    }
    if (!keep_targets) {
        gbuffer_.create(device_, render_extent_);
        createRenderTargets();
    }
    createOutputTargets();  // salida HDR / baja latencia de la swapchain nueva
    if (!keep_targets) {
        updateLightingDescriptors();
        updatePostDescriptors();
        ++scene_image_generation_;
    }

    const vk::SemaphoreCreateInfo semaphore_info{};
    render_finished_.clear();
    render_finished_.reserve(swapchain_.imageCount());
    for (std::uint32_t i = 0; i < swapchain_.imageCount(); ++i) {
        render_finished_.emplace_back(device_.handle(), semaphore_info);
    }
}

// -----------------------------------------------------------------------------
// Datos por frame
// -----------------------------------------------------------------------------

void VulkanRenderer::updateUniforms(const scene::Scene& scene, const scene::Camera& camera,
                                    std::uint32_t frame_index) {
    using core::Vec2;
    GpuCamera camera_data{};
    camera_data.view = camera.view();
    const core::Mat4 unjittered = camera.projection() * camera_data.view;
    camera_projection_ = camera.projection();
    camera_near_any_ = camera.nearPlane();
    if (!isolated()) {
        camera_near_ = camera.nearPlane();
        camera_far_ = camera.farPlane();
        camera_fov_ = camera.fovY();
    }

    // Jitter del TAA / escalado temporal: una fraccion de pixel distinta cada
    // frame (Halton 2,3), con mas fases cuanto mas se escala (como DLSS/FSR).
    const bool temporal = upscaling_ && graphics_.upscaler != Upscaler::Fsr1 && !isolated();
    Vec2 jitter_pixels{};
    if (temporal && render_extent_.width > 0) {
        const float ratio = static_cast<float>(outputExtent().width) / static_cast<float>(render_extent_.width);
        // (Ray Reconstruction pide 32 como poco, tambien sin escalar.)
        const auto phases = std::clamp(static_cast<std::uint32_t>(8.0f * ratio * ratio), rr_ready_ ? 32u : 8u, 64u);
        // Los dos ojos del casco, el mismo jitter (cada uno lleva su historia).
        if (!xrSecondEye()) jitter_index_ = jitter_index_ % phases + 1;
        const auto halton = [](std::uint32_t index, std::uint32_t base) {
            float f = 1.0f;
            float r = 0.0f;
            while (index > 0) {
                f /= static_cast<float>(base);
                r += f * static_cast<float>(index % base);
                index /= base;
            }
            return r;
        };
        jitter_pixels = Vec2{halton(jitter_index_, 2) - 0.5f, halton(jitter_index_, 3) - 0.5f};
    }
    const Vec2 jitter_ndc{render_extent_.width > 0 ? jitter_pixels.x * 2.0f / static_cast<float>(render_extent_.width) : 0.0f,
                         render_extent_.height > 0 ? jitter_pixels.y * 2.0f / static_cast<float>(render_extent_.height) : 0.0f};
    camera_data.projection = temporal ? core::translate(Vec3{jitter_ndc.x, jitter_ndc.y, 0.0f}) * camera.projection()
                                      : camera.projection();
    camera_data.view_projection = camera_data.projection * camera_data.view;
    // Con la que se dibuja la imagen HDR de este frame: si llega a la historia
    // del SSR (recordFilterHistoryCopies), con esta se reproyecta en ella.
    current_jittered_view_projection_ = camera_data.view_projection;
    jittered_projection_ = camera_data.projection;
    // Vectores de movimiento: sin jitter, este frame y el anterior (las caras
    // de la sonda no cuentan).
    camera_data.unjittered_view_projection = unjittered;
    camera_data.previous_view_projection = isolated() ? unjittered : motion_view_projection_;
    // zw: resolucion interna (la teselacion mide los bordes en pixeles).
    camera_data.jitter = Vec4{jitter_ndc.x, jitter_ndc.y, static_cast<float>(render_extent_.width),
                              static_cast<float>(render_extent_.height)};
    camera_data.motion[0] = motion_offset_;
    // DELTA_TIME de los .crshader (lo que avanza TIME, weather_time_): con el
    // se evalua vertex() en el frame anterior. 0 en las vistas aisladas (su
    // vista anterior es la misma: sin movimiento).
    camera_data.motion[1] = std::bit_cast<std::uint32_t>(isolated() ? 0.0f : frame_delta_seconds_);
    // z = 1: vista principal. lighting.frag deja ahi el alfa de la imagen HDR
    // a 0 (no la distancia: solo la leen las capturas de la sonda) y los
    // transparentes acumulan en el su opacidad: la mascara reactiva del TAA y
    // de FSR 3 (taa.frag, recordVendorUpscale).
    camera_data.motion[2] = isolated() ? 0u : 1u;
    // w: hasta que profundidad llega el arma en primera persona (comprimida:
    // de ella no se puede sacar la normal de la cara).
    camera_data.motion[3] = std::bit_cast<std::uint32_t>(!isolated() && viewmodel_draws_ > 0 ? viewmodel_depth_range_ : 0.0f);
    if (!isolated()) {
        jitter_ndc_ = jitter_ndc;
        taa_reproject_ = core::reprojection(motion_view_projection_, unjittered);
        history_view_projection_ = motion_view_projection_;
        motion_view_projection_ = unjittered;
        history_jittered_view_projection_ = main_jittered_view_projection_;
        main_jittered_view_projection_ = camera_data.view_projection;
    }
    previous_view_projection_ = camera_view_projection_;
    camera_view_projection_ = unjittered;
    camera_view_ = camera_data.view;
    // Se invierte una vez aqui para que el shader de iluminacion no tenga que
    // hacerlo por pixel al reconstruir la posicion del mundo.
    camera_data.inverse_view_projection = core::inverse(camera_data.view_projection);
    camera_data.position = toVec4(camera.position(), 1.0f);
    camera_position_ = camera.position();
    camera_orthographic_ = camera.orthographic();
    // La oclusion del cielo desde arriba: si toca rehacerla, donde (antes de
    // escribir las luces de este frame, que llevan su sitio). Una vez por frame.
    if (!xrSecondEye()) planSkyMap();
    // VR: las sombras salen de la camara que cubre los dos ojos.
    const scene::Camera& shadow_camera = shadow_camera_override_ != nullptr ? *shadow_camera_override_ : camera;

    camera_buffers_[frame_index].write(&camera_data, sizeof(camera_data));

    const scene::LightSet& lights = scene.lights();

    // --- Sombras de las luces locales ---
    // Va antes que las luces porque decide que hueco de sombra tiene cada una.
    // Con las sombras apagadas no se toca la cache: al volver a encenderlas
    // solo se redibuja lo que haya cambiado entretanto. Las caras de la sonda
    // usan los mapas tal como estan: su camara no debe decidir los huecos.
    if (shadowsOn() && !isolated() && !xrSecondEye()) {  // UNLIT: shadowsOn
        // Otras capas de render en un terreno o en los bloques (RM2-capas): las
        // luces con capas con sombra propias pueden dejar de verlos (o empezar
        // a verlos) y sus mapas en cache no lo sabrian. Pasa al cambiarlas a
        // mano: todos de nuevo.
        const std::uint64_t layer_key =
            (static_cast<std::uint64_t>(terrain_pass_.layersRevision()) << 32u) | voxel_layers_;
        if (layer_key != local_shadow_layer_key_) {
            local_shadow_layer_key_ = layer_key;
            local_shadows_.invalidate();
        }
        local_shadows_.update(shadow_camera, lights, LocalShadowMaps::kSpotResolution,
                              LocalShadowMaps::kPointResolution);
        requestLocalShadowMaps();
    }

    GpuLights light_data{};
    light_data.sun_direction_intensity =
        toVec4(core::normalize(lights.sun.direction), lights.sun.intensity);
    light_data.sun_color_ambient = toVec4(lights.sun.color, lights.ambient.intensity);
    // Hierba y arboles: hacia el sol, para su auto-sombra dentro de la masa
    // (la transmitancia que escriben en el G-buffer). Antes de grabar el frame
    // (recordGrassCull y el G-buffer de la vegetacion lo usan).
    {
        const Vec3 vegetation_to_sun = core::length(lights.sun.direction) > 1e-6f
                                           ? -core::normalize(lights.sun.direction)
                                           : Vec3{0.0f, 1.0f, 0.0f};
        terrain_pass_.setGrassLighting(vegetation_to_sun);
        foliage_pass_.setSun(vegetation_to_sun);
        fluid_pass_.setSun(vegetation_to_sun);
    }
    // w: fuerza de la sombra del sol para los rayos (rt_common.glsl). Sin sol
    // (la luna bajo el horizonte) 0: su rayo de sombra en cada impacto de la
    // GI y los reflejos no cambiaria nada (su luz ya es 0).
    const float sun_shadow = sunShadows() && lights.sun.intensity > 0.0f ? sun_shadow_strength_ : 0.0f;
    light_data.ambient_color = toVec4(lights.ambient.color, sun_shadow);
    // La sombra de las plantas y la hierba alta: donde caen sus mapas en este
    // frame. Los sigue la vista principal; las demas (sondas, Render Textures)
    // van sin ella. Una vez por frame.
    if (!isolated()) {
        if (!xrSecondEye()) {
            terrain_pass_.planPlantShadow(camera_position_,
                                          -Vec3{camera_view_.m[0][2], camera_view_.m[1][2], camera_view_.m[2][2]},
                                          world_origin_, sun_shadow);
        }
        const std::array<Vec4, 6>& plants = terrain_pass_.plantShadow();
        std::copy(plants.begin(), plants.end(), light_data.plant_shadow);
    }
    bindPlantShadow(frame_index);
    light_data.sky_sun = toVec4(lights.sky.to_sun, lights.sky.daylight);
    light_data.sky_moon = toVec4(lights.sky.to_moon, lights.sky.twilight);

    // El color de las luces locales va ya en lineal: los shaders lo usaban
    // con pow(c, 2.2) por luz y por pixel (y por paso de la volumetrica).
    const auto linear_color = [](const Vec3& c) {
        return Vec3{std::pow(std::max(c.x, 0.0f), 2.2f), std::pow(std::max(c.y, 0.0f), 2.2f),
                    std::pow(std::max(c.z, 0.0f), 2.2f)};
    };
    // Solo las que alcanzan algo de esta vista (su esfera toca el frustum):
    // cada pixel recorre la lista entera, y en una ciudad con interiores la
    // mitad estaban detras de la camara. Cada una conserva su hueco de sombra
    // (pointSlot del indice original). Con trazado de rayos (GI, reflejos o
    // path tracing; "wanted": tambien el frame en que se activa) se mandan
    // todas: los rayos ven lo que queda fuera de pantalla.
    //
    // Las que no caben (32 puntuales, 8 focos; RenderSync las da ordenadas por
    // cercania) y tocan la vista van por clusteres (cluster_lights_), sin tope:
    // buildLightClusters las reparte. Los rayos no las ven.
    const core::Frustum light_frustum(unjittered);
    const bool cull_lights = !rayTracingWanted();
    const auto in_view = [&](const Vec3& position, float range) {
        const Vec3 r{range, range, range};
        return light_frustum.intersects(core::Aabb{position - r, position + r});
    };
    // Que luces del UBO tienen capas con sombra propias (RM2-capas): sus rayos
    // de sombra no ven lo que esas capas quitan (rt_shadows.comp).
    rt_layer_points_ = 0;
    rt_layer_spots_ = 0;
    cluster_lights_.clear();
    std::int32_t point_count = 0;
    for (std::size_t index = 0; index < lights.points.size(); ++index) {
        const scene::PointLight& light = lights.points[index];
        const bool principal = point_count < static_cast<std::int32_t>(scene::kMaxPointLights);
        // Sin culling (rayos) las principales van aunque no se vean.
        const bool visible = (principal && !cull_lights) || in_view(light.position, light.range);
        if (!visible) continue;
        if (!principal) {
            GpuClusterLight& gpu = cluster_lights_.emplace_back();
            gpu.position_range = toVec4(light.position, light.range);
            gpu.color_intensity = toVec4(linear_color(light.color), light.intensity);
            gpu.params = Vec4{-2.0f, static_cast<float>(local_shadows_.pointSlot(index)),
                              light.cast_shadows ? light.shadow_strength : 0.0f, std::max(light.source_radius, 0.0f)};
            // (Puntual: sin cono; w = 1 si no ilumina los voxeles, PointLight::skip_voxels.)
            gpu.direction_inner.w = light.skip_voxels ? 1.0f : 0.0f;
            continue;
        }
        const std::int32_t i = point_count++;
        if (light.shadow_layers != scene::kAllRenderLayers) rt_layer_points_ |= 1u << static_cast<std::uint32_t>(i);
        light_data.points[i].position_range = toVec4(light.position, light.range);
        light_data.points[i].color_intensity = toVec4(linear_color(light.color), light.intensity);
        light_data.points[i].shadow = Vec4{
            static_cast<float>(local_shadows_.pointSlot(index)),
            light.cast_shadows ? light.shadow_strength : 0.0f, std::max(light.source_radius, 0.0f),
            light.skip_voxels ? 1.0f : 0.0f};  // w = 1: no ilumina los voxeles
    }
    light_data.point_count = point_count;
    // --- Luces puntuales por teselas de pantalla (lighting.frag) ---
    // Cada pixel recorria todas las de la vista aunque casi todas quedaran
    // fuera de su alcance. Aqui se marca en que teselas puede caer cada una:
    // la caja de su esfera proyectada, con margen. Solo en la vista principal
    // (las sondas, las Render Textures y los ojos de VR tienen otra camara y
    // otro tamano: sin teselas, todas las luces).
    light_data.light_tiles[0] = light_data.light_tiles[1] = light_data.light_tiles[2] = light_data.light_tiles[3] = 0;
    if (point_count > 0 && lightTilesEnabled() && !capturing_ && render_texture_target_ < 0 && xr_eye_target_ < 0 &&
        !xr_view_frame_ && render_extent_.width > 0 && render_extent_.height > 0) {
        const std::uint32_t width = render_extent_.width;
        const std::uint32_t height = render_extent_.height;
        const std::uint32_t tile = std::max((width + kMaxLightTileColumns - 1) / kMaxLightTileColumns, std::max((height + kMaxLightTileRows - 1) / kMaxLightTileRows, 16u));
        const std::uint32_t columns = (width + tile - 1) / tile;
        const std::uint32_t rows = (height + tile - 1) / tile;
        light_data.light_tiles[0] = light_data.light_tiles[1] = tile;
        light_data.light_tiles[2] = columns;
        light_data.light_tiles[3] = rows;
        std::fill(std::begin(light_data.point_tiles), std::begin(light_data.point_tiles) + columns * rows, 0u);
        for (std::int32_t i = 0; i < point_count; ++i) {
            const Vec4& sphere = light_data.points[i].position_range;
            const float r = sphere.w;
            float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
            bool everywhere = false;
            for (int corner = 0; corner < 8; ++corner) {
                const Vec4 p{sphere.x + ((corner & 1) ? r : -r), sphere.y + ((corner & 2) ? r : -r),
                             sphere.z + ((corner & 4) ? r : -r), 1.0f};
                const Vec4 clip = unjittered * p;
                if (clip.w < 0.01f) {
                    everywhere = true;  // la camara dentro (o a un lado) de su caja
                    break;
                }
                const float px = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(width);
                const float py = (clip.y / clip.w * 0.5f + 0.5f) * static_cast<float>(height);
                x0 = std::min(x0, px);
                x1 = std::max(x1, px);
                y0 = std::min(y0, py);
                y1 = std::max(y1, py);
            }
            // Margen de 2 pixeles (el jitter del TAA mueve la imagen menos de uno).
            const auto t = static_cast<float>(tile);
            const int c0 = everywhere ? 0 : std::clamp(static_cast<int>(std::floor((x0 - 2.0f) / t)), 0, static_cast<int>(columns));
            const int c1 = everywhere ? static_cast<int>(columns) - 1
                                      : std::clamp(static_cast<int>(std::floor((x1 + 2.0f) / t)), -1, static_cast<int>(columns) - 1);
            const int r0 = everywhere ? 0 : std::clamp(static_cast<int>(std::floor((y0 - 2.0f) / t)), 0, static_cast<int>(rows));
            const int r1 = everywhere ? static_cast<int>(rows) - 1
                                      : std::clamp(static_cast<int>(std::floor((y1 + 2.0f) / t)), -1, static_cast<int>(rows) - 1);
            const std::uint32_t bit = 1u << static_cast<std::uint32_t>(i);
            for (int row = r0; row <= r1; ++row) {
                for (int column = c0; column <= c1; ++column) {
                    light_data.point_tiles[static_cast<std::uint32_t>(row) * columns + static_cast<std::uint32_t>(column)] |= bit;
                }
            }
        }
    }

    // Los focos apagados simplemente no se envian. Los que no caben, como
    // las puntuales: por clusteres si tocan la vista.
    std::int32_t spot_count = 0;
    for (std::size_t index = 0; index < lights.spots.size(); ++index) {
        const scene::SpotLight& light = lights.spots[index];
        if (!light.enabled) {
            continue;
        }
        const bool principal = spot_count < static_cast<std::int32_t>(scene::kMaxSpotLights);
        // Como las puntuales: solo si su esfera toca la vista.
        const bool visible = (principal && !cull_lights) || in_view(light.position, light.range);
        if (!visible) continue;
        if (!principal) {
            GpuClusterLight& gpu = cluster_lights_.emplace_back();
            gpu.position_range = toVec4(light.position, light.range);
            gpu.color_intensity = toVec4(linear_color(light.color), light.intensity);
            gpu.direction_inner = toVec4(core::normalize(light.direction), std::cos(light.inner_angle));
            gpu.params = Vec4{std::cos(light.outer_angle), static_cast<float>(local_shadows_.spotSlot(index)),
                              light.cast_shadows ? light.shadow_strength : 0.0f, std::max(light.source_radius, 0.0f)};
            continue;
        }

        if (light.shadow_layers != scene::kAllRenderLayers) rt_layer_spots_ |= 1u << static_cast<std::uint32_t>(spot_count);
        GpuSpotLight& gpu = light_data.spots[spot_count];
        gpu.position_range = toVec4(light.position, light.range);
        gpu.direction_intensity = toVec4(core::normalize(light.direction), light.intensity);
        gpu.color_inner = toVec4(linear_color(light.color), std::cos(light.inner_angle));
        gpu.outer_shadow = Vec4{std::cos(light.outer_angle),
                                static_cast<float>(local_shadows_.spotSlot(index)),
                                light.cast_shadows ? light.shadow_strength : 0.0f,
                                std::max(light.source_radius, 0.0f)};
        ++spot_count;
    }
    light_data.spot_count = spot_count;
    // --- Luces de particula (VFX Graph, salida Luz) ---
    // Las que eligio VfxPass (tope por calidad y cvar, con fundidos), al final
    // de los clusteres: puntuales sin sombra, params.x = -3 (light_clusters.glsl:
    // caida lineal con exponente y si llegan a lo transparente). Ni en las
    // capturas de sondas (son de un instante) ni en los rayos.
    if (!capturing_) {
        for (const VfxLight& particle : vfx_pass_.gatherLights(frame_index, camera.position())) {
            if (!in_view(particle.position, particle.radius)) continue;
            GpuClusterLight& gpu = cluster_lights_.emplace_back();
            gpu.position_range = toVec4(particle.position, particle.radius);
            gpu.color_intensity = toVec4(particle.color, 1.0f);
            gpu.direction_inner = Vec4{particle.exponent, particle.affects_translucent ? 1.0f : 0.0f, 0.0f, 0.0f};
            gpu.params = Vec4{-3.0f, -1.0f, 0.0f, 0.0f};
        }
    }
    // --- Luces por clusteres (lighting.frag, glass.frag) ---
    // Columnas y filas de pantalla solo en la vista principal (como las
    // teselas); las sondas, las Render Textures y los ojos de VR, una tesela
    // con sus rebanadas de profundidad.
    buildLightClusters(unjittered, camera,
                       !capturing_ && render_texture_target_ < 0 && xr_eye_target_ < 0 && !xr_view_frame_ &&
                           render_extent_.width > 0 && render_extent_.height > 0,
                       frame_index);
    updatePsx(camera, lights, light_data, frame_index);
    // Sombras por rayos: con rayos por hardware y en la vista de pantalla, de
    // las luces locales que proyectan sombra y del sol (si esta sobre el
    // horizonte y da sombra).
    // Cascadas del sol con lector (F1-8): con el sol horneado y nada que las
    // lea, ni cascadas ni sombra del sol por rayos (la iluminacion no suma el
    // sol). En VR, lo del primer ojo.
    if (!xrSecondEye()) sun_cascades_needed_ = sunCascadesNeeded(lights.sun.direction);
    const bool sun_cascades = sun_cascades_needed_;
    {
        bool shadowed = false;
        for (std::int32_t i = 0; i < point_count; ++i) shadowed = shadowed || light_data.points[i].shadow.y > 0.0f;
        for (std::int32_t i = 0; i < spot_count; ++i) shadowed = shadowed || light_data.spots[i].outer_shadow.z > 0.0f;
        const bool traced = shadowsOn() && rayTracingActive() && !isolated() && !pathTraceReplacesLighting();
        const bool local = shadowed && traced;
        const bool sun = traced && sun_cascades && sun_shadow_strength_ > 0.0f && lights.sun.intensity > 0.0f &&
                         core::length(lights.sun.direction) > 1e-6f && core::normalize(lights.sun.direction).y < 0.0f;
        const bool planned = local || sun;
        if (!isolated()) {
            rt_shadows_planned_ = planned;
            rt_shadow_flags_ = (local ? 1u : 0u) | (sun ? 2u : 0u);
        }
        // y: vision nocturna para la luz de la luna y el cielo (lighting.frag):
        // de la hora, no de lo que se ve. 0 de dia, 0.9 con noche cerrada.
        const float adaptation = 0.01f + 0.3f * lights.sky.daylight;
        const float t = std::clamp((std::log2(adaptation) - std::log2(0.012f)) /
                                       (std::log2(0.09f) - std::log2(0.012f)), 0.0f, 1.0f);
        const float night = 1.0f - t * t * (3.0f - 2.0f * t);
        // z: destello de un rayo (sistema de ambiente); w: niebla en el
        // horizonte del cielo (0..1).
        // x: 1 = sombras por rayos de las luces locales, 2 = del sol (se suman);
        // 4 = sustituyen a los mapas (todo lo que proyecta sombra esta en la
        // escena de rayos: rt_shadow_casters_complete_).
        const std::uint32_t rt_bits =
            rt_shadow_flags_ | (rt_shadow_flags_ != 0 && rt_shadow_casters_complete_ ? 4u : 0u);
        light_data.rt_shadows = Vec4{planned ? static_cast<float>(rt_bits) : 0.0f,
                                     night * std::clamp(post_.night_vision, 0.0f, 1.0f) * 0.9f,
                                     std::max(precipitation_.flash, 0.0f), std::clamp(precipitation_.sky_fog, 0.0f, 1.0f)};
        // 8 = path tracing en tiempo real: la luz de las superficies ya viene
        // trazada en ssr_map (tracedSurface en lighting_body.glsl).
        if (pathTracingRealtimeNow()) light_data.rt_shadows.x = 8.0f;
    }
    {
        // Luz que reciben la lluvia y la nieve (HDR lineal): algo del sol
        // (menos con el cielo cubierto) y la del cielo.
        const auto lin = [](float c) { return std::pow(std::max(c, 0.0f), 2.2f); };
        const float covered = std::clamp(cloud_settings_.coverage, 0.0f, 1.0f);
        const Vec3 sun{lin(lights.sun.color.x), lin(lights.sun.color.y), lin(lights.sun.color.z)};
        const Vec3 amb{lin(lights.ambient.color.x), lin(lights.ambient.color.y), lin(lights.ambient.color.z)};
        // Sin el sol: el ambiente de los VFX "lit" (el sol, con su sombra, y
        // las luces locales los pone vfx.frag).
        vfx_ambient_light_ = Vec3{0.30f, 0.33f, 0.38f} * (lights.sky.daylight * (1.0f - 0.45f * covered)) +
                             amb * (lights.ambient.intensity * 0.3f);
        precipitation_light_ = sun * (lights.sun.intensity * 0.12f * (1.0f - 0.6f * covered)) + vfx_ambient_light_;
        // Las luces locales mas cercanas a la camara (contando desde el borde de su alcance), para la lluvia.
        precipitation_lamps_.clear();
        if (precipitation_.rain > 0.0f) {
            const Vec3 eye = camera.position();
            std::vector<std::pair<float, PrecipitationFrame::Lamp>> near_lamps;
            const auto add = [&](const Vec3& position, float range, PrecipitationFrame::Lamp lamp) {
                const float gap = core::length(position - eye) - range;
                if (range <= 0.0f || gap > 14.0f) return;  // (las gotas llegan a 14 m)
                lamp.position_range = toVec4(position, range);
                near_lamps.emplace_back(gap, lamp);
            };
            for (const scene::PointLight& light : lights.points) {
                PrecipitationFrame::Lamp lamp;
                lamp.color_inner = toVec4(linear_color(light.color) * light.intensity, 1.0f);
                add(light.position, light.range, lamp);
            }
            for (const scene::SpotLight& light : lights.spots) {
                PrecipitationFrame::Lamp lamp;
                lamp.color_inner = toVec4(linear_color(light.color) * light.intensity, std::cos(light.inner_angle));
                lamp.direction_outer = toVec4(core::normalize(light.direction), std::cos(light.outer_angle));
                add(light.position, light.range, lamp);
            }
            const std::size_t kept = std::min(near_lamps.size(), PrecipitationFrame::kMaxLamps);
            std::partial_sort(near_lamps.begin(), near_lamps.begin() + static_cast<std::ptrdiff_t>(kept), near_lamps.end(),
                              [](const auto& a, const auto& b) { return a.first < b.first; });
            for (std::size_t i = 0; i < kept; ++i) precipitation_lamps_.push_back(near_lamps[i].second);
        }
    }
    // Con el path tracing pintando la vista no se calculan (ver pathTraceReplacesLighting).
    const bool path_traced = pathTraceReplacesLighting();
    // 1 = SSAO, 2 = GTAO (lighting.frag lee ademas la normal doblada).
    // (El GTAO del modo compatible no trae normal doblada: se lee como el SSAO.)
    // Con la GI por rayos, solo el contacto (3).
    if (!post_.ambient_occlusion || path_traced) light_data.ssao_enabled = 0;
    else if (rayTracedGiActive()) light_data.ssao_enabled = contactOcclusionNow() ? 3 : 0;
    else light_data.ssao_enabled = gtaoActive() && !device_.compatMode() ? 2 : 1;
    // 2 = la de pantalla (sin rayos ni horneado): ve las briznas como muros.
    light_data.gi_enabled = (post_.global_illumination || bakedGiActive()) && !path_traced
                                ? (rayTracingWanted() || bakedGiActive() ? 1 : 2)
                                : 0;
    // --- Lluvia ---
    if (!isolated()) {
        weather_time_ += frame_delta_seconds_;
    }
    placeRainMap();
    lens_look_ = camera.forward().y;
    updateLensRain();
    GpuWeather weather{};
    weather.rain_view_projection = rain_view_projection_;
    const bool raining = rain_enabled_ && rainAvailable();
    weather.params = Vec4{raining ? wetness_ : 0.0f, raining ? puddles_ : 0.0f, weather_time_,
                          rain_map_ready_ || rain_map_due_ ? 1.0f : 0.0f};
    // La zona inundada no depende de que llueva ahora (el agua sigue ahi).
    const bool flooded = water_enabled_ && waterAvailable();
    weather.flood = Vec4{water_center_.x, water_center_.y, flooded ? water_radii_.x : 0.0f,
                         flooded ? water_radii_.y : 0.0f};
    // Nieve acumulada y tinte de la estacion (sistema de ambiente).
    weather.snow = Vec4{std::clamp(precipitation_.snow_cover, 0.0f, 1.0f), std::max(precipitation_.snow_thickness, 0.0f),
                        std::clamp(precipitation_.snow_melt, 0.0f, 1.0f), std::clamp(precipitation_.season_tint, 0.0f, 1.0f)};
    // Decals (estampas, charcos y humedad locales; GpuDecalBuffer). Solo los
    // que tocan esta vista (los kMaxDecals huecos para los que se ven, no para
    // los primeros de la lista) y, en la vista principal, por teselas de
    // pantalla: cada pixel del G-buffer solo prueba los de su tesela
    // (gbuffer_surface.glsl).
    const bool decal_tiles = !capturing_ && render_texture_target_ < 0 && xr_eye_target_ < 0 && !xr_view_frame_ &&
                             render_extent_.width > 0 && render_extent_.height > 0;
    const float decal_tile_w =
        std::ceil(static_cast<float>(std::max(render_extent_.width, 1u)) / static_cast<float>(kDecalTileColumns));
    const float decal_tile_h =
        std::ceil(static_cast<float>(std::max(render_extent_.height, 1u)) / static_cast<float>(kDecalTileRows));
    GpuDecalHeader decal_header{};
    if (decal_tiles) {
        decal_header.tile_columns = kDecalTileColumns;
        decal_header.tile_rows = kDecalTileRows;
        decal_header.tiles = Vec4{1.0f / decal_tile_w, 1.0f / decal_tile_h, 0.0f, 0.0f};
    }
    decal_scratch_.clear();
    decal_mask_scratch_.assign(static_cast<std::size_t>(kDecalTileCount) * kDecalMaskWords, 0u);
    std::uint32_t decal_count = 0;
    for (const Decal& decal : decals_) {
        if (decal_count >= kMaxDecals) break;
        if (!scene::layersVisible(decal.layers, view_layers_)) continue;  // capas de render (RM2-capas)
        // La caja en el mundo: sus 8 esquinas (la caja unidad deshecha).
        const core::Mat4 decal_to_world = core::inverse(decal.world_to_decal);
        std::array<Vec3, 8> corners{};
        Vec3 low{1e30f, 1e30f, 1e30f};
        Vec3 high{-1e30f, -1e30f, -1e30f};
        for (int c = 0; c < 8; ++c) {
            const Vec4 p = decal_to_world * Vec4{(c & 1) ? 0.5f : -0.5f, (c & 2) ? 0.5f : -0.5f,
                                                 (c & 4) ? 0.5f : -0.5f, 1.0f};
            corners[static_cast<std::size_t>(c)] = Vec3{p.x, p.y, p.z};
            low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        if (!light_frustum.intersects(core::Aabb{low, high})) continue;
        if (decal_tiles) {
            // Teselas que cubre su caja proyectada (2 pixeles de margen; con
            // la camara dentro o al lado de la caja, todas).
            float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
            bool everywhere = false;
            // Tambien la caja subida 1 m: la hierba tine sus briznas con el
            // decal de su raiz (gbuffer_surface.glsl, surface_decal_root) y
            // las puntas caen en teselas por encima de la caja.
            for (int k = 0; k < 16 && !everywhere; ++k) {
                const Vec3 corner = corners[static_cast<std::size_t>(k & 7)] + Vec3{0.0f, k >= 8 ? 1.0f : 0.0f, 0.0f};
                const Vec4 clip = unjittered * Vec4{corner.x, corner.y, corner.z, 1.0f};
                if (clip.w < 0.01f) {
                    everywhere = true;
                    break;
                }
                const float px = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<float>(render_extent_.width);
                const float py = (clip.y / clip.w * 0.5f + 0.5f) * static_cast<float>(render_extent_.height);
                x0 = std::min(x0, px);
                x1 = std::max(x1, px);
                y0 = std::min(y0, py);
                y1 = std::max(y1, py);
            }
            const int last_column = static_cast<int>(kDecalTileColumns) - 1;
            const int last_row = static_cast<int>(kDecalTileRows) - 1;
            const int c0 = everywhere ? 0 : std::clamp(static_cast<int>(std::floor((x0 - 2.0f) / decal_tile_w)), 0, last_column);
            const int c1 = everywhere ? last_column
                                      : std::clamp(static_cast<int>(std::floor((x1 + 2.0f) / decal_tile_w)), 0, last_column);
            const int r0 = everywhere ? 0 : std::clamp(static_cast<int>(std::floor((y0 - 2.0f) / decal_tile_h)), 0, last_row);
            const int r1 = everywhere ? last_row
                                      : std::clamp(static_cast<int>(std::floor((y1 + 2.0f) / decal_tile_h)), 0, last_row);
            const std::uint32_t word = decal_count >> 5u;
            const std::uint32_t bit = 1u << (decal_count & 31u);
            for (int row = r0; row <= r1; ++row) {
                for (int column = c0; column <= c1; ++column) {
                    const auto tile = static_cast<std::uint32_t>(row) * kDecalTileColumns + static_cast<std::uint32_t>(column);
                    decal_mask_scratch_[tile * kDecalMaskWords + word] |= bit;
                }
            }
        }
        ++decal_count;
        GpuDecal& gpu = decal_scratch_.emplace_back();
        gpu.world_to_decal = decal.world_to_decal;
        gpu.color = toVec4(decal.color, decal.opacity);
        gpu.axis = toVec4(core::normalize(decal.axis), decal.angle_fade);
        // Imagenes: ranura de loadDecalTexture -> capa del atlas (-1 mientras
        // se carga: el decal va sin ella).
        gpu.params = Vec4{static_cast<float>(decal.type), static_cast<float>(decalLayer(decal.texture)),
                          std::clamp(decal.edge_softness, 0.001f, 0.5f), decal.amount};
        gpu.material = Vec4{decal.roughness, decal.roughness_amount, decal.metallic, decal.normal_strength};
        gpu.channels = Vec4{static_cast<float>(decalLayer(decal.normal_texture)),
                            static_cast<float>(decalLayer(decal.orm_texture)),
                            static_cast<float>(decalLayer(decal.emission_texture)), 0.0f};
        gpu.emission = Vec4{std::max(decal.emission.x, 0.0f), std::max(decal.emission.y, 0.0f),
                            std::max(decal.emission.z, 0.0f), 0.0f};
    }
    decal_header.count = decal_count;
    if (frame_index < decal_buffers_.size() && decal_buffers_[frame_index].isValid()) {
        const VulkanBuffer& decal_buffer = decal_buffers_[frame_index];
        decal_buffer.write(&decal_header, sizeof(decal_header));
        if (!decal_scratch_.empty()) {
            decal_buffer.write(decal_scratch_.data(), sizeof(GpuDecal) * decal_scratch_.size(), kDecalBufferDecalsOffset);
        }
        // Las mascaras solo con teselas (sin ellas el shader no las lee).
        if (decal_tiles && decal_count > 0) {
            decal_buffer.write(decal_mask_scratch_.data(), sizeof(std::uint32_t) * decal_mask_scratch_.size(),
                               kDecalBufferMasksOffset);
        }
    }
    // yzw: hacia el sol, para la auto-sombra del parallax (0 = sin sol).
    const Vec3 to_sun = lights.sun.intensity > 0.0f && core::length(lights.sun.direction) > 1e-6f
                            ? -core::normalize(lights.sun.direction)
                            : Vec3{};
    weather.decal_info = Vec4{static_cast<float>(decal_count), to_sun.x, to_sun.y, to_sun.z};
    // Lightmaps (gbuffer_surface.glsl): modo, sombra horneada del sol y vista de depuracion.
    weather.lightmap = lightmapUniform(lights.sun.direction);
    // Detalle de cerca: lo que se ve ampliado (en las sondas no se nota).
    weather.detail = Vec4{capturing_ || !std::isfinite(user_graphics_.texture_detail)
                              ? 0.0f
                              : std::clamp(user_graphics_.texture_detail, 0.0f, 2.0f),
                          std::clamp(applied_texture_filtering_.lod_bias, -1.0f, 2.0f), 0.0f, 0.0f};
    // Zonas de fuego: suelo y vegetacion quemados (fire_burn.glsl).
    {
        const std::array<Vec4, kFireZoneSlots> rects = fire_pass_.zoneRects();
        for (std::uint32_t i = 0; i < kFireZoneSlots && i < kMaxFireZones; ++i) weather.fire_zones[i] = rects[i];
        // Luz del humo (HDR lineal): el sol (o la luna) y el cielo.
        const auto lin = [](float c) { return std::pow(std::max(c, 0.0f), 2.2f); };
        const float covered = std::clamp(cloud_settings_.coverage, 0.0f, 1.0f);
        const Vec3 sun{lin(lights.sun.color.x), lin(lights.sun.color.y), lin(lights.sun.color.z)};
        const Vec3 amb{lin(lights.ambient.color.x), lin(lights.ambient.color.y), lin(lights.ambient.color.z)};
        fire_lighting_.to_sun = core::length(lights.sun.direction) > 1e-6f ? -core::normalize(lights.sun.direction)
                                                                          : Vec3{0.0f, 1.0f, 0.0f};
        fire_lighting_.sun_color = sun * (lights.sun.intensity * 0.35f * (1.0f - 0.5f * covered));
        fire_lighting_.ambient = Vec3{0.32f, 0.36f, 0.42f} * (lights.sky.daylight * 0.55f) +
                                 amb * (lights.ambient.intensity * 0.5f);
    }
    water_pass_.covered(camera_position_, weather.covered, GpuWeather::kLakes);
    std::copy(std::begin(weather.covered), std::end(weather.covered), light_data.water_places);
    if (Vec4 deep, shallow; water_pass_.look(deep, shallow)) {
        // (La cuenta de waterExtinction, water_common.glsl.)
        const float per_meter = 2.3f / std::max(shallow.w, 0.05f);
        light_data.water_lost = Vec4{(1.05f - std::clamp(shallow.x, 0.0f, 1.0f)) * per_meter, (1.05f - std::clamp(shallow.y, 0.0f, 1.0f)) * per_meter,
                                     (1.05f - std::clamp(shallow.z, 0.0f, 1.0f)) * per_meter, 1.0f};
        light_data.water_deep = deep;
        light_data.water_shallow = shallow;
    }
    weather_buffers_[frame_index].write(&weather, sizeof(weather));
    // w: lo que el LOD de la camara deja desviarse la malla (m por metro de
    // distancia): los rayos salen por encima de la malla que ve la camara.
    light_data.rain = Vec4{weather.params.x, weather.params.y, weather.params.z, lod_error_per_meter_};
    light_data.flood = weather.flood;

    // --- Nubes ---
    // Con el cielo fotografiado no hay nubes volumetricas: la foto trae las
    // suyas.
    // x: nubes; y, z: niebla por altura (densidad y caida con la altura).
    // w: cobertura de las nubes (el cielo cubierto da una luz ambiente gris).
    // Sin cobertura no se dibujan (cloudsActive): la iluminacion no las lee.
    light_data.clouds = Vec4{cloudsActive() ? 1.0f : 0.0f, std::max(post_.fog_density, 0.0f),
                             std::max(post_.fog_height_falloff, 0.0001f),
                             cloudsActive() ? std::clamp(cloud_settings_.coverage, 0.0f, 1.0f) : 0.0f};
    {
        // Tramo de la niebla por altura (0 = sin limite por arriba).
        const float fog_min = std::max(post_.fog_min_distance, 0.0f);
        const float fog_max = post_.fog_max_distance > 0.0f ? std::max(post_.fog_max_distance, fog_min) : 1.0e9f;
        // z: perspectiva aerea (Luz fisica; aerial_perspective.glsl), 0 = no.
        // Analitica: vale igual en las caras de la sonda (reflejos con el mismo aire).
        const float aerial = std::isfinite(post_.aerial_perspective)
                                 ? std::clamp(post_.aerial_perspective, 0.0f, 16.0f)
                                 : 0.0f;
        // w: altura de la base, en las coordenadas de la escena (el origen
        // flotante tambien se mueve en vertical).
        light_data.fog_range = Vec4{fog_min, fog_max, aerial,
                                    static_cast<float>(static_cast<double>(post_.fog_base_height) - world_origin_[1])};
        const auto lin = [](float c) { return std::pow(std::clamp(c, 0.0f, 1.0f), 2.2f); };
        light_data.fog_color = Vec4{lin(post_.fog_color.x), lin(post_.fog_color.y), lin(post_.fog_color.z),
                                    std::clamp(post_.fog_sky, 0.0f, 1.0f)};  // w: cuanto tapa las nubes de arriba
        coat_rays_planned_ = coatRaysNow();
        light_data.air_volume = Vec4{airReach(), airSlices(), fogInVolume() ? 1.0f : 0.0f, coat_rays_planned_ ? 1.0f : 0.0f};
        fog_lights_ = {light_data.air_volume, light_data.fog_color, light_data.fog_range};
    }
    // y: luz volumetrica. No en las caras de la sonda: su imagen es de la
    // camara de pantalla.
    // z: sombras de contacto (largo del rayo); no en la sonda (su depth es otro).
    // w: numero de frame (0..63) para el ruido que el TAA promedia (sombras de
    // contacto); -1 sin filtro temporal (entonces el shader no usa ruido).
    const bool temporal_filter = upscaling_ && graphics_.upscaler != Upscaler::Fsr1 && !isolated();
    light_data.environment = Vec4{environmentActive() ? 1.0f : 0.0f,
                                  volumetricActive() ? 1.0f : 0.0f,
                                  post_.contact_shadows && !capturing_ ? std::max(post_.contact_shadow_length, 0.0f) : 0.0f,
                                  temporal_filter ? static_cast<float>(noise_frame_ % 64u) : -1.0f};
    if (!isolated()) {
        // El viento se acumula (cambiar su direccion no hace saltar las nubes)
        // y da la vuelta donde el ruido se repite: sin salto y sin perder
        // precision con el editor abierto muchas horas.
        const float wind_angle = cloud_settings_.wind_direction * (core::kPi / 180.0f);
        cloud_wind_offset_[0] = std::fmod(cloud_wind_offset_[0] + static_cast<double>(std::cos(wind_angle) *
                                              cloud_settings_.wind_speed * frame_delta_seconds_), VolumetricClouds::kPeriod);
        cloud_wind_offset_[1] = std::fmod(cloud_wind_offset_[1] + static_cast<double>(std::sin(wind_angle) *
                                              cloud_settings_.wind_speed * frame_delta_seconds_), VolumetricClouds::kPeriod);
        // El de la niebla (m/s), tambien acumulado.
        fog_wind_offset_[0] += static_cast<double>(post_.fog_wind.x) * frame_delta_seconds_;
        fog_wind_offset_[1] += static_cast<double>(post_.fog_wind.y) * frame_delta_seconds_;
        fog_wind_offset_[2] += static_cast<double>(post_.fog_wind.z) * frame_delta_seconds_;
    }

    // Sonda de reflexion: el cubo nuevo entra fundiendose con el anterior.
    // No se refleja a si misma mientras se captura.
    if (!isolated()) {
        probe_fade_ = std::min(probe_fade_ + frame_delta_seconds_ / kProbeFadeSeconds, 1.0f);
        if (probe_enabled_ && probe_ready_ && !rayTracingActive()) {
            const std::uint32_t previous = 1 - probe_cube_;
            light_data.probes[probe_cube_] = toVec4(probe_centers_[probe_cube_], probe_fade_);
            if (probe_fade_ < 1.0f) {
                light_data.probes[previous] =
                    toVec4(probe_centers_[previous], 1.0f - probe_fade_);
            }
            // La confianza en cada cubo (probeCaptureDue): la iluminacion la
            // aplica a su peso.
            light_data.probe_trust = Vec4{probe_trust_[0], probe_trust_[1], 0.0f, 0.0f};
        }
    }

    // Exposicion: de noche el ojo se adapta a la oscuridad, asi que se abre.
    // Sin esto la noche seria negra y el dia quedaria quemado.
    constexpr float kDayExposure = 1.15f;
    constexpr float kNightExposure = 2.6f;
    exposure_ = kNightExposure + (kDayExposure - kNightExposure) * lights.sky.daylight;
    if (!isolated()) last_daylight_ = lights.sky.daylight;

    // --- Cielo fisico ---
    sky_push_.sun = toVec4(lights.sky.to_sun, kSunIlluminance);

    // Luz direccional activa (sol o luna) para el suelo del entorno del IBL,
    // en la misma escala lineal que la pasada de iluminacion.
    const auto to_linear = [](float c) { return std::pow(c, 2.2f); };
    ibl_light_radiance_ = Vec3{to_linear(lights.sun.color.x), to_linear(lights.sun.color.y),
                               to_linear(lights.sun.color.z)} *
                          lights.sun.intensity;
    ibl_to_light_ = -core::normalize(lights.sun.direction);
    sky_push_.moon = toVec4(lights.sky.to_moon, kMoonIlluminance);
    // Color del cielo del componente Sky (degradado o tinte del sol).
    fillSkyColors(sky_push_, sky_colors_, lights.sky.to_sun);
    // El cielo se ve desde donde esta la camara: a la altura de las nubes hay la
    // mitad de aire encima. De 25 en 25 m (no se nota): asi, al andar, la LUT y el
    // IBL siguen valiendo de un frame a otro (recordSkyLutPass).
    if (!isolated()) {
        const double altitude = static_cast<double>(camera_position_.y) + world_origin_[1];
        sky_push_.sun_tint.w = static_cast<float>(std::clamp(std::floor(altitude / 25.0) * 0.025, 0.0, 60.0));
    }

    // --- Nubes: lo de esta vista (VolumetricClouds) ---
    {
        VolumetricClouds::View view{};
        view.to_light = ibl_to_light_;
        view.light_radiance = ibl_light_radiance_;
        view.to_sun = lights.sky.to_sun;
        view.camera = core::Vec3{camera_data.position.x, camera_data.position.y, camera_data.position.z};
        for (int axis = 0; axis < 3; ++axis) view.world_origin[axis] = world_origin_[axis];
        view.wind_offset[0] = cloud_wind_offset_[0];
        view.wind_offset[1] = cloud_wind_offset_[1];
        // Destello de un rayo dentro de las nubes (sistema de ambiente).
        view.flash = toVec4(precipitation_.flash_position, std::max(precipitation_.flash, 0.0f));
        view.aerial = light_data.fog_range.z;
        view.delta = frame_delta_seconds_;
        view.steps = post_.cloud_steps;
        view.shadow_interval = post_.cloud_shadow_interval;
        view.active = cloudsActive();
        // El cielo nublado en todas direcciones: algo lo refleja, no solo da luz.
        view.dome = rayTracingActive() || (!water_pass_.empty() && !(water_sight_on_ && water_sight_.hidden()));
        view.isolated = isolated();
        view.probe = capturing_;
        view.second_eye = xrSecondEye();
        light_data.cloud_shadow = clouds_.update(frame_index, cloud_settings_, view);
        // La luz ambiente ya lleva las nubes: no hace falta agrisarla.
        if (clouds_.lightsSky()) light_data.clouds.w = 0.0f;
        // Sin trazado de rayos: lo que tapa el cielo desde arriba. Uno que toca
        // redibujar (planSkyMap) se dibuja en este mismo frame, antes de la
        // iluminacion: tambien vale. (Antes, tras crearlo o mover el origen,
        // ese frame iba sin el y los interiores daban un destello de cielo.)
        light_data.sky_map = (sky_map_drawn_ || sky_map_redraw_) && skyMapWanted() ? sky_map_params_ : Vec4{};
        light_data.sky_map_depth = sky_map_depth_;
    }
    // w: de donde salen las sombras del sol (SunShadowSource): 0 cascadas,
    // 1 el sol entero en las sondas (.crbake v1-3: lighting.frag no lo suma
    // otra vez), 2 visibilidad horneada en el lightmap (.crbake v4).
    light_data.sky_map_depth.w = static_cast<float>(static_cast<int>(sunShadowSource(lights.sun.direction)));
    // z: hasta donde llegan las sombras de contacto (m; lighting.frag las funde).
    light_data.sky_map_depth.z = std::clamp(post_.contact_shadow_distance, 1.0f, 500.0f);

    // --- Rayos de luz: el sol proyectado en pantalla ---
    // Con w = 0 se proyecta la direccion (un punto en el infinito).
    light_shaft_push_ = GpuLightShaftPush{};
    const vk::Extent2D extent = outputExtent();
    light_shaft_push_.aspect =
        static_cast<float>(extent.width) / static_cast<float>(std::max(extent.height, 1u));
    // Sin el jitter del TAA: los rayos de luz y los destellos se aplican a la
    // imagen ya resuelta; con el, el sol temblaba medio pixel cada frame.
    const Vec4 sun_clip = camera_data.unjittered_view_projection * toVec4(lights.sky.to_sun, 0.0f);
    // El sol en pantalla tambien para los destellos de la lente.
    sun_screen_weight_ = 0.0f;
    if (sun_clip.w > 0.0f) {
        const float u = sun_clip.x / sun_clip.w * 0.5f + 0.5f;
        const float v = sun_clip.y / sun_clip.w * 0.5f + 0.5f;
        sun_screen_uv_ = core::Vec2{u, v};
        const float outside = std::max(-u, std::max(u - 1.0f, std::max(-v, std::max(v - 1.0f, 0.0f))));
        sun_screen_weight_ = (1.0f - smoothstepf(0.0f, 0.15f, outside)) *
                             smoothstepf(-0.02f, 0.08f, lights.sky.to_sun.y);
    }
    if (post_.light_shafts && sun_clip.w > 0.0f) {
        const float u = sun_clip.x / sun_clip.w * 0.5f + 0.5f;
        const float v = sun_clip.y / sun_clip.w * 0.5f + 0.5f;
        light_shaft_push_.sun_uv = core::Vec2{u, v};

        // Se apagan poco a poco cuando el sol sale de la pantalla o se pone.
        const float outside = std::max(-u, std::max(u - 1.0f, std::max(-v, std::max(v - 1.0f, 0.0f))));
        light_shaft_push_.intensity = (1.0f - smoothstepf(0.0f, 0.6f, outside)) *
                                      smoothstepf(-0.02f, 0.08f, lights.sky.to_sun.y);
    }

    // z: los lightmaps llevan la irradiancia (Fase 3: lighting.frag no suma el
    // cielo ni la GI en esos pixeles); w: SSAO sobre lo horneado (0..1).
    light_data.probe_trust.z = lightmapsActive() && baked_.lightmaps.has_irradiance ? 1.0f : 0.0f;
    light_data.probe_trust.w = lightmap_ao_;
    // Disco solar tenido y peso del degradado del cielo (lighting.frag). El
    // tinte del sol fisico (setSunDiskTint) va encima del del Sky.
    light_data.sky_tint = core::Vec4{sky_push_.sun_tint.x * sun_disk_tint_.x, sky_push_.sun_tint.y * sun_disk_tint_.y,
                                     sky_push_.sun_tint.z * sun_disk_tint_.z, sky_push_.custom.x};
    // Sondas de reflexion colocadas de esta vista (VulkanRendererReflectionProbes.cpp).
    fillPlacedProbes(light_data, camera.position(), frame_index);
    updateFireVolumes(frame_index, camera_data, light_data);
    // Lado negativo: hay humo de algun fuego que da sombra (cloudSunlight).
    if (fire_volumes_.shadows()) light_data.cloud_shadow.w = -std::max(light_data.cloud_shadow.w, 1.0f);
    light_buffers_[frame_index].write(&light_data, sizeof(light_data));
    updateTransparentFog(frame_index, camera_data, light_data);  // v3-transparentes
    // Luces que ve el path tracing (sin lo que cambia cada frame: lluvia).
    if (!isolated()) {
        std::uint64_t hash = 1469598103934665603ull;
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(&light_data);
        const auto add = [&](std::size_t from, std::size_t size) {
            for (std::size_t i = from; i < from + size; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
        };
        add(0, offsetof(GpuLights, probes));
        // La niebla de la formula va dentro de la suma de caminos; la del
        // volumen se pone encima y puede cambiar sin empezar de nuevo.
        if (volumetricActive()) {
            hash ^= 1;
        } else {
            add(offsetof(GpuLights, clouds) + sizeof(float), 2 * sizeof(float));
            add(offsetof(GpuLights, fog_range), sizeof(core::Vec4));
            add(offsetof(GpuLights, fog_color), sizeof(core::Vec4));
        }
        if (hash != path_tracing_lights_hash_) {
            path_tracing_lights_hash_ = hash;
            path_tracing_reset_ = true;
        }
    }

    // --- Cascadas de sombra ---
    // Dependen de la camara y del sol, asi que se recalculan cada frame. En VR,
    // una vez por frame (el primer ojo, con la camara de los dos): el segundo
    // usa las mismas cascadas ya dibujadas.
    if (!xrSecondEye()) {
        // Alcance de las sombras del sol por gama (F2-8: 60 m en Bajo, 80 en
        // Medio; antes 100 en todos), con el presupuesto adaptativo. Al
        // cambiar, cambia el encuadre y las cascadas se rehacen solas.
        // El jugador puede fijarlo en Opciones (Graphics.set("shadow_distance", m)); 0 = el que diga la
        // luz de la escena (Light > Cascadas, a la escala de esta gama) o, sin el, el automatico.
        // Movil: 35 m en Baja, 50 en Media, 70 en Alta (antes 100 en todos:
        // en una Mali-G52 las cuatro cascadas de un mundo de voxeles eran la
        // mitad del frame, 70 ms).
        static constexpr float kMobileShadowDistance[] = {35.0f, 50.0f, 70.0f, 100.0f};
        const scene::SunCascadeSettings& sun_settings = lights.sun.cascades;
        const float automatic_distance = mobile_level_ >= 0 ? kMobileShadowDistance[std::clamp(mobile_level_, 0, 3)]
                                         : budget_.enabled() && tierBiasActive() ? shadowDistanceFor(hardware_.tier)
                                                                                 : 100.0f;
        const float scene_distance =
            sun_settings.distance <= 0.0f ? automatic_distance
            : mobile_level_ >= 0          ? std::min(sun_settings.distance, automatic_distance)
                                          : std::clamp(sun_settings.distance * automatic_distance * 0.01f, 10.0f, 1000.0f);
        const float shadow_distance = user_graphics_.shadow_distance > 0.0f
                                          ? std::clamp(user_graphics_.shadow_distance, 40.0f, 1000.0f)
                                          : scene_distance;
        if (cascades_.shadowDistance() != shadow_distance) cascades_.setShadowDistance(shadow_distance);
        if (cascades_.distribution() != sun_settings.distribution) cascades_.setDistribution(sun_settings.distribution);
        cascades_.setManualSplits({sun_settings.splits[0], sun_settings.splits[1], sun_settings.splits[2]});
        // Alcance en altura (Graphics.set("shadow_height", m), 64..512; 0 =
        // automatico): cuanto se extiende cada cascada hacia el sol para que
        // los objetos altos fuera de su caja sigan tapando, y la ventana
        // vertical de la ocupacion de voxeles de los rayos. En automatico las
        // cascadas siguen con 60 m (precision y sesgo de siempre): los voxeles
        // ya proyectan desde cualquier altura (sin plano cercano, depth clamp)
        // y la ocupacion mira 192 m hacia arriba (islas flotantes).
        const float shadow_height =
            user_graphics_.shadow_height > 0.0f ? std::clamp(user_graphics_.shadow_height, 64.0f, 512.0f) : 0.0f;
        const float caster_margin = shadow_height > 0.0f ? shadow_height : scene::ShadowCascades::kDefaultCasterMargin;
        if (cascades_.casterMargin() != caster_margin) cascades_.setCasterMargin(caster_margin);
        voxel_pass_.setOccupancyHeight(shadow_height > 0.0f ? shadow_height : 192.0f);
        cascades_.update(shadow_camera, lights.sun, shadow_map_.resolution());
        // Para recordActorShadows: la camara de las sombras (profundidad de
        // vista de cada tramo), lo largas que son y el trozo de vista de cada
        // cascada.
        shadow_view_position_ = shadow_camera.position();
        shadow_view_forward_ = shadow_camera.forward();
        {
            // Sombra de un objeto de altura h: h / tan(elevacion del sol), con
            // tope (sol rasante) para no meterlo en todas las cascadas.
            const Vec3 to_sun = core::normalize(lights.sun.direction) * -1.0f;
            const float horizontal = std::sqrt(to_sun.x * to_sun.x + to_sun.z * to_sun.z);
            shadow_length_per_meter_ = std::min(horizontal / std::max(to_sun.y, 0.1f), 10.0f);
        }
        shadow_light_travel_ = core::normalize(lights.sun.direction);
        // Trozo de vista de cada cascada: +50 % de campo (aguanta un giro de
        // un cuarto del campo de vision; si gira mas se redibuja, abajo) y
        // engordado lo que la camara puede desplazarse antes de redibujarla
        // (shadow_slice_pad_). La sombra se barre hasta el fondo de la caja de
        // la cascada (2 * radio + margen de proyectores de ShadowCascades,
        // 60 m) en vez de un alcance fijo.
        shadow_slices_valid_ = !shadow_camera.orthographic();
        if (shadow_slices_valid_) {
            const core::Mat4 view = shadow_camera.view();
            const float fov = std::min(shadow_camera.fovY() * 1.5f, 2.6f);  // radianes: tope ~150 grados
            const float aspect = shadow_camera.aspectRatio() * 1.3f;
            const float kCascadeCasterMargin = cascades_.casterMargin();  // GraphicsSettings::shadow_height
            const float map_size = static_cast<float>(std::max(shadow_map_.resolution(), 1u));
            for (std::uint32_t c = 0; c < scene::kShadowCascadeCount; ++c) {
                const scene::ShadowCascade& cascade = cascades_.cascade(c);
                const float slice_near =
                    c == 0 ? shadow_camera.nearPlane()
                           : std::max(cascades_.cascade(c - 1).split_distance * 0.85f, shadow_camera.nearPlane());
                const float slice_far = std::max(cascade.split_distance * 1.1f, slice_near + 0.01f);
                shadow_slice_frustums_[c] = core::Frustum(core::perspective(fov, aspect, slice_near, slice_far) * view);
                const float radius = cascade.texel_world_size * map_size * 0.5f;
                shadow_slice_reach_[c] = 2.0f * radius + kCascadeCasterMargin;
                shadow_slice_pad_[c] = 0.1f * cascade.split_distance;
                // Su esquina mas baja, con lo que la camara puede moverse.
                const float half_v = std::tan(fov * 0.5f), half_h = half_v * aspect;
                const float along = shadow_view_forward_.y;
                const float across = std::sqrt(std::max(1.0f - along * along, 0.0f));  // vertical de "arriba" de la camara
                const float down = along - across * half_v - half_h * std::abs(shadow_camera.right().y);
                shadow_slice_lowest_[c] = shadow_view_position_.y +
                                          std::min(down * slice_far, down * slice_near) - shadow_slice_pad_[c] - 0.5f;
            }
        }

        // Actualizacion escalonada (como Unreal y Frostbite): redibujar las cuatro
        // cascadas cada frame era casi la mitad del frame en Bistro, y las
        // lejanas, que cubren toda la escena, apenas cambian de un frame a otro.
        //   cascada 0: cada frame, 1: cada 2, 2 y 3: cada 4 (por turnos).
        // Se fuerza si la camara se alejo mas del 10% del alcance de la cascada
        // desde que se dibujo. Una cascada que no se redibuja se sigue leyendo
        // con la matriz con la que se dibujo (el escenario no se ha movido).
        // Las caras de la sonda dibujan todas desde su camara y ensucian el
        // mapa: la siguiente vista de pantalla las rehace todas.
        // Detalle de sombras (LODs y palanca del presupuesto): si cambia, las
        // cascadas guardadas ya no son las de ahora.
        const std::uint32_t detail_key = (post_.lods ? 1u : 0u) | (static_cast<std::uint32_t>(
                                                                        budget_.level(Lever::ShadowDetail)) << 1);
        const bool detail_changed = detail_key != cascade_detail_key_;
        if (!isolated()) cascade_detail_key_ = detail_key;
        // Sin sombras del sol (o sin quien las lea: sun_cascades) basta con
        // dejar el mapa limpio (nada ocluye) una vez: borrar las cuatro capas
        // cada frame (y antes copiarlas de la cache) no cambiaba nada.
        const bool kept_clear = !sun_cascades && cascades_clear_ && !isolated();
        // Otras capas con sombra del sol (Light.shadow_layers, RM-capas): las
        // cascadas guardadas (y su cache) tienen otros proyectores.
        // (RM2-capas: y si los bloques o la vegetacion entran o salen de ellas.)
        const std::uint32_t layer_casters = (scene::layersVisible(voxel_layers_, sun_shadow_layers_) ? 1u : 0u) |
                                            (scene::layersVisible(foliage_layers_, sun_shadow_layers_) ? 2u : 0u);
        const bool layers_changed =
            sun_shadow_layers_ != cascade_shadow_layers_ || layer_casters != cascade_layer_casters_;
        if (!isolated()) {
            cascade_shadow_layers_ = sun_shadow_layers_;
            cascade_layer_casters_ = layer_casters;
        }
        const bool redraw_all = !kept_clear && (isolated() || !cascades_valid_ || !sun_cascades || actor_set_reset_ ||
                                                detail_changed || layers_changed);
        const std::uint64_t far_period = 4ull * budget_.farCascadeInterval();
        // La cache de lo estatico solo con animados que proyectan sombra (se
        // crea al frame siguiente; se suelta tras ~10 s sin ninguno).
        if (!isolated() && !xrSecondEye()) {
            const bool animated = sun_cascades && (!viewmodel_shadow_draws_.empty() || !animated_casters_.empty());
            if (animated) shadow_cache_used_frame_ = frame_count_;
            const bool want = shadow_map_.canCacheStatic() && !(shadow_memory_tight_ && shadow_map_.resolution() >= 4096) &&
                              (animated || (shadow_map_.hasStaticCache() && frame_count_ - shadow_cache_used_frame_ < 600));
            if (want != shadow_map_.hasStaticCache()) {
                want_shadow_cache_ = want;
                shadow_cache_dirty_ = true;
            }
        }
        const bool static_cache = shadow_map_.hasStaticCache();
        if (!isolated()) {
            ++cascade_frame_;
        }
        // Lo que se mueve solo, sin que cambie ningun transform: el viento en
        // la vegetacion, la hierba y las hojas de los bloques. Con eso en la
        // escena las cascadas siguen su turno aunque nada mas cambie.
        // El terreno no: su sombra es fija (la hierba no va a las cascadas) y
        // lo que cambia de el (teselas que entran o salen, se esculpe, otros
        // trozos) lo vigila su firma (TerrainPass::shadowSignature, abajo).
        // Antes contaba, y con un terreno en la escena las cascadas se
        // redibujaban por turno aunque nada cambiara. La vegetacion solo si
        // tiene arboles proyectando sombra en esa cascada (cuenta de la GPU, un
        // par de frames tarde; al acercarse la camara se mueve y redibuja igual).
        // Las sombras de los .crshader con vertex() tambien (banderas, olas):
        // dibujadas en los ultimos 2 s (con este turno, una cascada lejana se
        // dibuja al menos cada pocos frames mientras la sigan viendo).
        const bool surface_vertex_shadows = surface_shadow_frame_ != 0 && frame_count_ - surface_shadow_frame_ < 120;
        const auto self_animated = [&](std::uint32_t cascade) {
            return (!foliage_pass_.empty() && foliage_pass_.cascadeShadowCasters(cascade) > 0) || !voxel_pass_.empty() ||
                   surface_vertex_shadows;
        };
        // Giro que aguanta el trozo de vista de una cascada (shadow_slice_
        // frustums_: +50 % de campo, un cuarto del campo a cada lado; algo
        // menos para ir con margen).
        const float turn_cos = std::cos(std::min(shadow_camera.fovY() * 0.22f, 1.2f));
        const auto same_framing = [](const scene::ShadowCascade& a, const scene::ShadowCascade& b) {
            return std::memcmp(&a.light_view_projection, &b.light_view_projection, sizeof(core::Mat4)) == 0 &&
                   std::memcmp(&a.split_distance, &b.split_distance, sizeof(float)) == 0 &&
                   std::memcmp(&a.texel_world_size, &b.texel_world_size, sizeof(float)) == 0;
        };
        // Actores animados (esqueleto) que proyectan sombra dentro de una cascada.
        const auto animated_inside = [this](const scene::ShadowCascade& cascade, std::uint32_t index) {
            const core::Frustum frustum(cascade.light_view_projection, /*ignore_near=*/true);
            const float min_radius = cascade.texel_world_size * budget_.shadowMinTexels();
            const auto inside = [&](const ActorDraw& draw) {
                if (!draw.cast_shadows) return false;
                if (draw.per_submesh && (!draw.mobile || draw.bounds_radius < min_radius)) return false;
                if (!animatedShadowInCascade(draw, index)) return false;  // su sombra no cae en esta cascada
                const Vec3 r{draw.bounds_radius, draw.bounds_radius, draw.bounds_radius};
                return frustum.intersects(core::Aabb{draw.bounds_center - r, draw.bounds_center + r});
            };
            // (Y la sombra del arma en primera persona, RM2-capas.)
            return std::any_of(animated_casters_.begin(), animated_casters_.end(),
                               [&](std::uint32_t d) { return inside(actor_draws_[d]); }) ||
                   std::any_of(viewmodel_shadow_draws_.begin(), viewmodel_shadow_draws_.end(), inside);
        };
        // Con el path tracing en tiempo real la sombra de las superficies la
        // trazan los rayos: estos mapas solo los leen el aire, las particulas y
        // el cristal, y les vale el turno lento.
        const bool maps_for_air = pathTracingRealtimeNow();
        for (std::uint32_t i = 0; i < scene::kShadowCascadeCount; ++i) {
            const scene::ShadowCascade& current = cascades_.cascade(i);
            bool due = redraw_all;
            if (!due && !kept_clear) {
                const std::uint64_t f = cascade_frame_;
                // (En el movil Baja y Media, siempre: su GPU no aguanta dos
                // cascadas por frame en un mundo de voxeles.)
                if (maps_for_air || budget_.level(Lever::ShadowDetail) >= 2 || (mobile_level_ >= 0 && mobile_level_ <= 1)) {
                    // Gama baja: la cercana cada 2 frames y la siguiente cada
                    // 4, intercaladas con las lejanas (cada frame dibuja una
                    // sola: ~1 cascada por frame en vez de 2). Con un frame de
                    // retraso valen igual: se leen con la matriz con la que se
                    // dibujaron, y donde no lleguen (la camara giro)
                    // lighting.frag usa la siguiente.
                    due = (i == 0 && f % 2 == 0) || (i == 1 && f % 4 == 1) || (i == 2 && f % far_period == 3) ||
                          (i == 3 && f % far_period == 7);
                } else {
                    due = i == 0 || (i == 1 && f % 2 == 0) || (i == 2 && f % far_period == 1) ||
                          (i == 3 && f % far_period == 3);
                }
                // Mismo encuadre que el que tiene la capa (camara, sol y escena
                // quietos) y nada que se mueva solo: la capa ya tiene
                // exactamente lo que se dibujaria. Redibujarla por turno (y
                // copiarla de la cache) era la mitad del frame en un PC de gama
                // baja con la camara quieta (Bistro: 2.8 de 5.2 ms). Sin cache,
                // los animados de dentro siguen su turno: se deforman sin
                // cambiar de sitio. Lo que si se mueve lo fuerza mas abajo.
                // (Salvo que algo pequeno haya cambiado dentro desde que se
                // dibujo: cascade_stale_, abajo.)
                if (due && !self_animated(i) && !cascade_stale_[i] && same_framing(current, rendered_cascades_[i]) &&
                    (static_cache || !animated_inside(current, i))) {
                    due = false;
                }
                const Vec3 moved = shadow_camera.position() - rendered_cascade_camera_[i];
                const float limit = 0.1f * current.split_distance;
                due = due || core::dot(moved, moved) > limit * limit;
                // Sus proyectores se filtraron con el trozo de vista de cuando
                // se dibujo: si la camara giro mas de lo que ese trozo aguanta,
                // faltarian sombras de lo que ahora se ve.
                due = due || (shadow_slices_valid_ &&
                              core::dot(shadow_view_forward_, rendered_cascade_forward_[i]) < turn_cos);
                // El terreno que cae en ella cambio (tesela, esculpido, LOD de
                // sus trozos). Con el prepare() del frame anterior (el de este
                // va despues, en el command buffer): un frame de retraso.
                due = due || cascadeTerrainSignature(i) != terrain_shadow_signature_[i];

                // Algo se movio dentro de la cascada (donde estaba o donde esta):
                // su sombra guardada ya no vale. En las lejanas (2 y 3) solo si
                // es grande para sus texeles: un personaje animado esta siempre
                // junto a la camara, dentro de las cuatro, y forzaba a redibujar
                // cada frame las que cubren todo el mapa (en Play, 18 ms de
                // sombras de 22; ningun escalador podia ayudar). Lo pequeno sigue
                // su turno (cada 4 frames); de cerca lo dibujan la 0 y la 1.
                // Con la cache de lo estatico, los animados no cuentan: se dibujan
                // encima cada frame sin tocar lo demas.
                // Lo pequeno (o lo que entra y sale con el streaming) deja la
                // cascada "pendiente": su turno ya no se salta aunque el
                // encuadre sea el mismo (si no, no llegaba nunca).
                const float min_radius = i >= 2 ? 8.0f * current.texel_world_size : 0.0f;
                if (!due && !maps_for_air && !moved_spheres_.empty()) {
                    const core::Frustum frustum(current.light_view_projection, /*ignore_near=*/true);
                    for (std::size_t s = 0; s < moved_spheres_.size(); ++s) {
                        const core::Vec4& sphere = moved_spheres_[s];
                        if (static_cache && moved_sphere_animated_[s]) continue;
                        const Vec3 r{sphere.w, sphere.w, sphere.w};
                        const Vec3 c{sphere.x, sphere.y, sphere.z};
                        if (!frustum.intersects(core::Aabb{c - r, c + r})) continue;
                        if (sphere.w < min_radius) {
                            cascade_stale_[i] = true;
                            continue;
                        }
                        due = true;
                        break;
                    }
                }
            }
            cascade_due_[i] = due;
            if (due) {
                cascade_stale_[i] = false;
                rendered_cascades_[i] = current;
                rendered_cascade_camera_[i] = shadow_camera.position();
                rendered_cascade_forward_[i] = shadow_view_forward_;
            }
            // Actores animados dentro de la cascada (con la matriz con la que
            // se dibujo): se copian la cache y ellos encima.
            cascade_had_animated_[i] = cascade_animated_[i] && !redraw_all;
            cascade_animated_[i] = static_cache && sun_cascades && animated_inside(rendered_cascades_[i], i);
        }
        cascades_valid_ = !isolated() && sun_cascades;
        cascades_clear_ = !sun_cascades;
        if (!isolated() && (layers_changed || actor_set_reset_)) far_level_valid_ = {};
        planFarShadows(shadow_camera, lights.sun, sun_cascades);
    }

    GpuShadows shadow_data{};
    std::array<float, scene::kShadowCascadeCount> splits{};
    std::array<float, scene::kShadowCascadeCount> texels{};

    for (std::uint32_t i = 0; i < scene::kShadowCascadeCount; ++i) {
        const scene::ShadowCascade& cascade = rendered_cascades_[i];
        shadow_data.light_view_projection[i] = cascade.light_view_projection;
        splits[i] = cascades_.cascade(i).split_distance;
        texels[i] = cascade.texel_world_size;
    }

    shadow_data.split_distances = Vec4{splits[0], splits[1], splits[2], splits[3]};
    shadow_data.texel_world_sizes = Vec4{texels[0], texels[1], texels[2], texels[3]};
    shadow_data.params = Vec4{static_cast<float>(shadow_map_.resolution()),
                              sunShadows() ? sun_shadow_strength_ : 0.0f,
                              drawModeNow() == SceneDrawMode::Unlit       ? 2.0f
                              : drawModeNow() == SceneDrawMode::Wireframe ? 3.0f
                              : lightmapDebugView() > 0                   ? 4.0f
                              : cascade_debug_                            ? 1.0f
                                                                          : 0.0f,
                              std::clamp(lights.sun.cascades.blend, 0.0f, 0.5f)};
    // Sombras lejanas: los niveles ya dibujados (o que se dibujan este frame),
    // del mas fino al que mas cubre, y lo animado.
    if (shadow_map_.hasFarLayer()) {
        std::array<float, scene::kFarShadowTiles> far_texels{};
        std::uint32_t levels = 0;
        for (; levels < far_level_count_ && far_level_valid_[levels]; ++levels) {
            shadow_data.far_view_projection[levels] = far_levels_[levels].light_view_projection;
            far_texels[levels] = far_levels_[levels].texel_world_size;
        }
        const bool animated = levels > 0 && far_animated_on_;
        if (animated) {
            shadow_data.far_view_projection[scene::kFarShadowLevels] = far_animated_.light_view_projection;
            far_texels[scene::kFarShadowLevels] = far_animated_.texel_world_size;
        }
        shadow_data.far_texels = Vec4{far_texels[0], far_texels[1], far_texels[2], far_texels[3]};
        shadow_data.far_params =
            Vec4{static_cast<float>(levels), animated ? 1.0f : 0.0f,
                 3.0f / static_cast<float>(std::max(shadow_map_.farTileSize(), 1u)), static_cast<float>(scene::kFarShadowLayer)};
    }

    shadow_buffers_[frame_index].write(&shadow_data, sizeof(shadow_data));

    GpuLocalShadows local_data{};
    for (std::uint32_t slot = 0; slot < scene::kMaxShadowedSpotLights; ++slot) {
        const scene::SpotShadow& spot = local_shadows_.spots()[slot];
        local_data.spot_view_projection[slot] = spot.light_view_projection;
        local_data.spot_params[slot] = Vec4{spot.texel_scale, 0.0f, 0.0f, 0.0f};
    }
    for (std::uint32_t slot = 0; slot < scene::kMaxShadowedPointLights; ++slot) {
        const scene::PointShadow& point = local_shadows_.points()[slot];
        for (std::uint32_t face = 0; face < scene::kPointShadowFaceCount; ++face) {
            local_data.point_view_projection[slot * scene::kPointShadowFaceCount + face] =
                point.face_view_projection[face];
        }
        local_data.point_params[slot] = Vec4{point.texel_scale, point.fade, 0.0f, 0.0f};
    }
    local_data.params = Vec4{static_cast<float>(LocalShadowMaps::kSpotResolution),
                             static_cast<float>(LocalShadowMaps::kPointResolution),
                             shadowsOn() ? 1.0f : 0.0f, lod_error_per_meter_};  // UNLIT: shadowsOn

    local_shadow_buffers_[frame_index].write(&local_data, sizeof(local_data));
}

// -----------------------------------------------------------------------------
// Dibujado
// -----------------------------------------------------------------------------

void VulkanRenderer::drawFrame(const scene::Scene& scene, bool present) {
    // Perdida la GPU, ya no se dibuja (todo daria ErrorDeviceLost otra vez).
    // Si la vio otro hilo (una espera con tope en el streaming), el aviso y
    // la excepcion salen aqui, una vez, en el hilo principal.
    static std::atomic<bool> raised{false};
    if (VulkanDevice::deviceLostOccurred()) {
        VulkanDevice::notifyDeviceLost();
        if (raised.exchange(true)) return;
        throw vk::DeviceLostError("drawFrame: la GPU ya se habia perdido (" + VulkanDevice::deviceLostReport().where +
                                  ")");
    }
    // GPU-DIAG: CRAMION_SIMULATE_DEVICE_LOST=<segundos> simula una perdida de la GPU a los N s de juego
    // (prueba del cierre: informe, aviso y salida limpia sin colgar la GPU de verdad).
    static const double simulate_after = [] {
        const char* value = std::getenv("CRAMION_SIMULATE_DEVICE_LOST");
        return value != nullptr ? std::atof(value) : 0.0;
    }();
    static const auto simulate_start = std::chrono::steady_clock::now();
    if (simulate_after > 0.0 &&
        std::chrono::duration<double>(std::chrono::steady_clock::now() - simulate_start).count() > simulate_after) {
        raised = true;
        device_.reportDeviceLost("simulacro", "CRAMION_SIMULATE_DEVICE_LOST (prueba, no es un fallo real)");
        VulkanDevice::notifyDeviceLost();
        throw vk::DeviceLostError("drawFrame: simulacro de dispositivo perdido (CRAMION_SIMULATE_DEVICE_LOST)");
    }
    try {
        drawFrameUnguarded(scene, present);
    } catch (const vk::DeviceLostError& e) {
        raised = true;
        // Antes subia hasta el catch final del programa sin saber que paso.
        // Ahora: informe con las marcas y VK_EXT_device_fault (una vez; si lo
        // detecto antes una espera con tope, ya esta escrito) y el aviso al
        // editor (autoguardado) en este hilo, antes de relanzar.
        device_.reportDeviceLost("drawFrame", e.what());
        VulkanDevice::notifyDeviceLost();
        throw;
    }
}

void VulkanRenderer::drawFrameUnguarded(const scene::Scene& scene, bool present) {
    if (!initialized_) {
        return;
    }

    // Cambio de tamano pendiente: se recrea y este frame no se dibuja. Lo que
    // se preparo para el (la interfaz del editor apunta a la imagen de la
    // escena) era de las imagenes que se acaban de destruir; el siguiente
    // frame ya se construye con las nuevas. Una herramienta puede evitarse el
    // frame perdido llamando antes a applyPendingResize().
    if (framebuffer_resized_ && applyPendingResize()) {
        return;
    }
    if (!swapchain_.isValid()) {
        return;
    }
    if (dlss_awaited_ && !dlss_.starting()) finishDlssStart();
    if (triangles_dirty_) {
        triangles_dirty_ = false;
        triangle_count_ = 0;
        for (const auto& model : scene.models()) triangle_count_ += model->indices.size() / 3;
    }
    // Salida de imagen (VulkanRendererOutput.cpp): otra LUT .cube y, con baja
    // latencia, la espera antes del frame (si el bucle no la hizo ya).
    updateColorLut();
    if (present && xr_eye_target_ < 0 && render_texture_target_ < 0) latencySleep();
    if (local_shadow_maps_dirty_) applyLocalShadowMaps();
    if (shadow_cache_dirty_) applyShadowCache();
    if (texture_filtering_dirty_) applyTextureFiltering();
    applyAirVolume();
    applyTransparents();  // v3-transparentes
    applyGlassTargets();
    // En VR la segunda vista del editor (Escena y Juego a la vez) no se
    // dibuja: el casco necesita la GPU para llegar a sus Hz.
    if (!present && xr_eye_target_ < 0 && render_texture_target_ < 0 && xrViewsMode()) {
        return;
    }
    // VR estereo, segundo ojo: su propio estado temporal mientras se dibuja.
    struct EyeStateScope {
        VulkanRenderer& renderer;
        bool active;
        ~EyeStateScope() {
            if (active) renderer.swapEyeState();
        }
    } eye_scope{*this, xrSecondEye() && xrEyeStateReady()};
    if (eye_scope.active) swapEyeState();

    const vk::raii::Device& device = device_.handle();
    const vk::raii::Fence& fence = in_flight_fences_[current_frame_];

    using TimingClock = std::chrono::steady_clock;
    const auto since = [](TimingClock::time_point t) {
        return std::chrono::duration<float, std::milli>(TimingClock::now() - t).count();
    };
    TimingClock::time_point stage = TimingClock::now();
    // Con tope (VulkanDevice::waitFence): un cuelgue de la GPU se trata como
    // dispositivo perdido, con su informe, en vez de colgar el programa.
    {
        CR_FX_ZONE("Esperar a la GPU (fence)");
        device_.waitFence(*fence, "fence del frame");
    }
    latencyFenceDone(current_frame_);  // medida de la latencia sin present_wait
    const float fence_wait = since(stage);
    frame_timings_.fence_wait_ms += fence_wait;
    fence_wait_total_ms_ += fence_wait;
    // La GPU ya no lee las propiedades de este hueco.
    if (current_frame_ < surface_param_used_.size()) surface_param_used_[current_frame_] = 0;
    // Modelos reemplazados que ya no usa ningun frame en vuelo.
    for (RetiredModel& retired : retired_models_) {
        if (retired.frames_left > 0) --retired.frames_left;
    }
    std::erase_if(retired_models_, [](const RetiredModel& r) { return r.frames_left == 0; });
    // Envios sin espera (streaming de terrenos, capas, vegetacion) que ya
    // terminaron: sus command buffers y staging. Solo consulta fences.
    device_.collectAsync();
    // La captura de la sonda que termino en la GPU: su cubo pasa a usarse.
    finishProbeCapture();
    // Texturas de decal que terminaron de cargarse en su hilo: a su ranura.
    adoptDecalTextures();
    // Texturas de decal cargadas desde el uso anterior de este hueco: a su
    // set ahora que ningun command buffer en vuelo lo usa.
    if ((decal_sets_dirty_ & (1u << current_frame_)) != 0) {
        writeDecalTextureDescriptors(static_cast<int>(current_frame_));
        decal_sets_dirty_ &= ~(1u << current_frame_);
    }
    // Atlas de lightmaps subido sin esperar que ya llego (y el set de este hueco).
    adoptLightmapAtlas();
    // Vegetacion subida en segundo plano: se cambia por la de antes.
    stage = TimingClock::now();
    if (foliage_pass_.pollAsync()) staticGeometryChanged();
    frame_timings_.async_poll_ms += since(stage);
    // (Solo en los frames de la pantalla: la interfaz se dibuja en ellos.)
    if (render_texture_target_ < 0 && xr_eye_target_ < 0) {
        for (RetiredRenderTexture& retired : retired_render_textures_) {
            if (retired.frames_left > 0) --retired.frames_left;
        }
        std::erase_if(retired_render_textures_, [](const RetiredRenderTexture& r) { return r.frames_left == 0; });
        video_textures_.collectRetired();
    }

    // Autoenfoque: lo que midio la GPU la ultima vez que se uso este hueco.
    readDofFocus(current_frame_);

    // Picking que se grabo la ultima vez que se uso este hueco: ya termino.
    if (pick_in_flight_[current_frame_]) {
        pick_in_flight_[current_frame_] = false;
        std::uint32_t id = 0;
        std::memcpy(&id, pick_buffers_[current_frame_].mapped(), sizeof(id));
        PickResult result = pick_requests_[current_frame_];
        // Actor + 1 en los 20 bits bajos, hueco de material en los altos.
        const std::uint32_t actor_id = id & 0xFFFFFu;
        result.hit = actor_id != 0;
        result.actor = actor_id != 0 ? actor_id - 1 : 0;
        result.material = id >> 20;
        pick_result_ = result;
    }

    // Resultado del culling en GPU de la ultima vez que se uso este hueco.
    const GpuCulling::Stats culling = gpu_culling_.readStats(current_frame_);
    if (drawn_report_wait_ > 0) --drawn_report_wait_;
    virtual_geometry_.readStats(current_frame_, virtual_view_stats_);
    // VR con las vistas del casco dibujadas: la ventana solo enseña la ultima
    // (sin volver a dibujar la escena: costaba lo mismo que el casco y lo
    // dejaba a la mitad de frames). No mide: deja en su hueco los tiempos del ojo.
    mirror_only_ = present && xr_views_active_ && xrViewsMode();
    const bool profiled = !mirror_only_ && gpu_profiler_.collect(current_frame_);
    if (profiled) gpu_total_ms_ += gpu_profiler_.lastTotalMilliseconds();  // todas las vistas (gpuTotalMs)
    {
        // El presupuesto recibe una muestra cuando hay una nueva (antes, en
        // cada frame la media del perfilador: en el 2.o frame aun era 0 y la
        // del presupuesto se quedaba en 0 para siempre en las GPU lentas), con
        // los tiempos de ese frame sin medias (la del perfilador tardaba
        // segundos en ver un cambio y a pocos FPS aprendia ahorros de nada).
        // GI horneada: la palanca Gi no hace nada (las sondas no miran
        // global_illumination), asi que el gobernador no gasta un paso en
        // ella. Sin tope en cuanto deja de estar horneada.
        budget_.setLevelCap(Lever::Gi, bakedGiActive() ? 0 : 255);
        bool budget_frame = false;
        float gpu_ms = 0.0f;
        const std::vector<GpuTiming>* budget_passes = &gpu_profiler_.lastTimings();
        if (xrViewsMode()) {
            // En VR cuenta el frame entero del casco: los tiempos del ojo
            // derecho se guardan y, con los del izquierdo del mismo frame
            // (sombras, cielo y su vista), se mide contra los Hz del casco.
            budget_extra_ms_ = 0.0f;
            budget_extra_passes_.clear();
            budget_passes = &gpu_profiler_.timings();
            if (profiled) {
                const int eye = slot_xr_eye_[current_frame_];
                if (eye == 1) xr_right_eye_gpu_ms_ = gpu_profiler_.lastTotalMilliseconds();
                if (eye == 0) {
                    budget_frame = true;
                    gpu_ms = gpu_profiler_.lastTotalMilliseconds() +
                             (xr_.stereo() || stereo_emulation_ ? xr_right_eye_gpu_ms_ : 0.0f);
                }
            }
        } else if (!gpu_profiler_.supported()) {
            // Sin timestamps de GPU (algunas de movil, Mali y PowerVR
            // antiguas): el tiempo del frame entero hace de tiempo de GPU (con
            // VSync no baja de los Hz, pero si la GPU no llega es lo que
            // tarda), medido entre vistas principales (las Render Textures y
            // la segunda vista del editor van dentro).
            budget_frame = present && !xr_views_active_;
        } else if (profiled && slot_budget_extra_[current_frame_]) {
            // Lo que se recogio es de una vista extra (Render Texture, segunda
            // vista del editor): se suma a la siguiente muestra de la principal
            // (el presupuesto mide todo lo que cuesta el frame).
            budget_extra_ms_ += gpu_profiler_.lastTotalMilliseconds();
            for (const GpuTiming& t : gpu_profiler_.lastTimings()) {
                auto it = std::find_if(budget_extra_passes_.begin(), budget_extra_passes_.end(),
                                       [&](const GpuTiming& e) { return e.name == t.name; });
                if (it == budget_extra_passes_.end()) budget_extra_passes_.push_back(t);
                else it->milliseconds += t.milliseconds;
            }
        } else if (profiled) {
            budget_frame = true;
            gpu_ms = gpu_profiler_.lastTotalMilliseconds() + budget_extra_ms_;
            if (!budget_extra_passes_.empty()) {
                budget_passes_ = gpu_profiler_.lastTimings();
                for (const GpuTiming& e : budget_extra_passes_) {
                    auto it = std::find_if(budget_passes_.begin(), budget_passes_.end(),
                                           [&](const GpuTiming& t) { return t.name == e.name; });
                    if (it == budget_passes_.end()) budget_passes_.push_back(e);
                    else it->milliseconds += e.milliseconds;
                }
                budget_passes = &budget_passes_;
            }
            budget_extra_ms_ = 0.0f;
            budget_extra_passes_.clear();
        }
        if (budget_frame) {
            // Segundos desde la muestra anterior (los frames sin muestra van
            // dentro).
            const auto now = std::chrono::steady_clock::now();
            const float dt = last_budget_time_.time_since_epoch().count() == 0
                                 ? 0.0f
                                 : std::chrono::duration<float>(now - last_budget_time_).count();
            last_budget_time_ = now;
            if (!gpu_profiler_.supported()) gpu_ms = std::min(dt, 0.5f) * 1000.0f;
            if (!budget_suspended_) budget_.update(std::min(dt, 0.5f), gpu_ms, *budget_passes);
        }
        // Suelo de la resolucion interna con la salida de ahora (cambia al
        // redimensionar la vista).
        updateRenderScaleFloor();
        post_ = mobilePost(budget_.apply(firePost(user_post_)));
        // Sesgo de LOD por gama (F2-8), con el presupuesto adaptativo: la
        // palanca Lod multiplica encima.
        if (budget_.enabled() && tierBiasActive()) post_.lod_pixel_error *= lodScaleFor(hardware_.tier);
        if (lod_pixel_error_ == 0.0f) post_.lods = false;
        if (lod_pixel_error_ > 0.0f) post_.lod_pixel_error = lod_pixel_error_;
        if (const SceneDrawMode mode = drawModeNow();
            mode == SceneDrawMode::Unlit || mode == SceneDrawMode::Wireframe || lightmapDebugView() > 0) {
            post_.auto_exposure = false;
            post_.manual_exposure = 1.0f;
            post_.exposure_compensation = 0.0f;
            post_.bloom = false;
            post_.light_shafts = false;
            post_.volumetric_light = false;
            post_.vignette = false;
            post_.film_grain = 0.0f;
            post_.chromatic_aberration = 0.0f;
            post_.lens_distortion = 0.0f;
            post_.lens_flare = 0.0f;
            post_.motion_blur = false;
            post_.depth_of_field = false;
            post_.ambient_occlusion = false;
            post_.global_illumination = false;
            post_.reflections = false;
            post_.contact_shadows = false;
        }
        // Exposicion fija para comparar capturas (MCP set_lighting_mode).
        if (exposure_override_ > 0.0f && lightmapDebugView() == 0) {
            post_.auto_exposure = false;
            post_.manual_exposure = exposure_override_;
            post_.exposure_compensation = 0.0f;
        }
        if (accessibility_.reduce_motion) {
            // Accesibilidad: sin lo que marea.
            post_.motion_blur = false;
            post_.lens_distortion = 0.0f;
            post_.chromatic_aberration = 0.0f;
        }
        if (xr_view_frame_) {
            // VR: lo que marea o no tiene sentido pegado a los ojos.
            post_.motion_blur = false;
            post_.depth_of_field = false;
            post_.lens_distortion = 0.0f;
            post_.chromatic_aberration = 0.0f;
            post_.film_grain = 0.0f;
            // Efectos de pantalla calculados en la pantalla de cada ojo (con
            // proyecciones descentradas): los fantasmas del destello, la
            // vineta y los rayos radiales caen en sitios distintos en cada ojo
            // y no se fusionan (luces flotantes). La luz volumetrica si se
            // queda: va por rayos en el mundo.
            post_.lens_flare = 0.0f;
            post_.vignette = false;
            post_.light_shafts = false;
        }
        if (budget_.renderScale() != applied_budget_scale_) applyEffectiveGraphics();
    }
    gpu_visible_submeshes_ = culling.early + culling.late;
    occluded_submeshes_ = culling.occluded;

    // Huesos de este frame (tambien los usa la captura de la sonda).
    stage = TimingClock::now();
    // Streaming de la GPU: lo que no se ve sale y lo que se acerca vuelve, con
    // lo medido desde la ultima vez en todas las vistas (Render Textures, XR,
    // la vista de juego). ANTES de la lista de dibujo de este frame: si sale
    // algo despues, este frame intentaria dibujar un modelo ya vaciado.
    if (render_texture_target_ < 0 && xr_eye_target_ < 0 && present) {
        CR_FX_ZONE("Streaming de modelos (GPU)");
        streamModels(scene);
        updatePsxMeshes(scene);
        std::fill(model_pixels_.begin(), model_pixels_.end(), 0.0f);
        std::fill(model_texel_need_.begin(), model_texel_need_.end(), 0.0f);
        frame_timings_.stream_ms += since(stage);
    }
    if (!mirror_only_) {
        if (xr_view_frame_ && xr_stereo_view_) {
            // Los dos ojos ven el mismo movimiento de los objetos (del frame
            // anterior a este): el segundo parte de los mismos huesos previos.
            if (xrSecondEye()) {
                last_world_bones_ = stereo_last_world_bones_;
                last_bone_ranges_ = stereo_last_bone_ranges_;
            } else {
                stereo_last_world_bones_ = last_world_bones_;
                stereo_last_bone_ranges_ = last_bone_ranges_;
            }
        }
        // Histeresis de los objetos diminutos: solo la vista que se presenta
        // (misma condicion que secondary_view_, sin Render Textures ni VR).
        tiny_hysteresis_view_ = present && !xr_views_active_ && !xr_view_frame_ && render_texture_target_ < 0 &&
                                xr_eye_target_ < 0;
        // El registro de movimiento de los actores (por identidad) es de la
        // vista principal: la contraria de secondary_view_ (mas abajo).
        actor_motion_view_ = xr_view_frame_ || (present && !xr_views_active_);
        CR_FX_ZONE("Actores (render)");
        updateActors(scene, current_frame_);
    }
    frame_timings_.actors_ms += since(stage);

    // VR: la sonda se recaptura en el primer ojo (antes nunca: los ojos tienen
    // xr_eye_target_ >= 0 y la ventana es solo espejo, asi que el cubo de
    // antes de entrar al casco se quedaba para siempre, p. ej. reflejos de
    // dia de noche).
    // Con el casco activo, solo la cabeza: otra vista del editor movia
    // probe_last_camera_ y la posicion de captura entre cabeza y editor.
    // Sin casco, solo la vista que se presenta: la otra vista del editor
    // (Escena y Juego a la vez) capturaba la sonda desde SU camara y el cubo
    // iba y venia entre las dos.
    const bool probe_view = xr_view_frame_ ? !xrSecondEye()
                                           : (present && !xr_views_active_ && xr_eye_target_ < 0 && !xrViewsMode());
    if (render_texture_target_ < 0 && probe_view && !mirror_only_ && probeCaptureDue(scene)) {
        stage = TimingClock::now();
        // Las caras ajustan sus cascadas a su propia camara (no a la de la
        // cabeza, que dejaba sin sombras las caras de detras).
        const scene::Camera* shadow_override = shadow_camera_override_;
        shadow_camera_override_ = nullptr;
        CR_FX_ZONE("Sonda de reflexion");
        captureProbeFace(scene);
        shadow_camera_override_ = shadow_override;
        frame_timings_.probe_ms += since(stage);
    }
    stage = TimingClock::now();

    // Sin presentar (segunda vista del editor): sin imagen de la swapchain.
    const auto [acquire_result, image_index] =
        present ? swapchain_.handle().acquireNextImage(std::numeric_limits<std::uint64_t>::max(),
                                                       *image_available_[current_frame_], nullptr)
                : vk::ResultValue<std::uint32_t>(vk::Result::eSuccess, 0u);

    frame_timings_.acquire_ms += since(stage);
    if (acquire_result == vk::Result::eErrorOutOfDateKHR) {
        recreateSwapchain();
        return;
    }
    if (acquire_result != vk::Result::eSuccess && acquire_result != vk::Result::eSuboptimalKHR) {
        throw std::runtime_error("Fallo al adquirir la imagen de la swapchain: " +
                                 vk::to_string(acquire_result));
    }

    // Exposicion que calculo la GPU la ultima vez que se uso este hueco de
    // frame (la fence garantiza que la copia termino).
    GpuExposureState exposure_state{};
    std::memcpy(&exposure_state, exposure_readback_[current_frame_].mapped(),
                sizeof(exposure_state));
    if (exposure_state.initialized > 0.5f) {
        displayed_exposure_ = post_.auto_exposure ? exposure_state.exposure : exposure_;
        displayed_luminance_ = exposure_state.average_luminance;
    }

    const auto now = std::chrono::steady_clock::now();
    // La vista secundaria (Escena y Juego visibles a la vez: la otra, sin
    // presentar) no avanza el reloj: si lo hacia, la principal solo veia el
    // trozo de frame desde la secundaria y la auto-exposicion (y el
    // presupuesto) iban varias veces mas lentos en el editor que en el juego.
    // Misma condicion que secondary_view_ (mas abajo).
    if (!xr_view_frame_ && (!present || xr_views_active_)) {
        frame_delta_seconds_ = 0.0f;
    } else {
        frame_delta_seconds_ =
            (frame_count_ == 0 || last_frame_time_.time_since_epoch().count() == 0)
                ? 0.0f
                : std::chrono::duration<float>(now - last_frame_time_).count();
        last_frame_time_ = now;
    }
    if (xr_view_frame_ && !xrSecondEye()) {
        // La vista del casco avanza el tiempo (nubes, agua, particulas): desde
        // la anterior del casco, no desde el espejo de la ventana.
        frame_delta_seconds_ = last_xr_view_time_.time_since_epoch().count() == 0
                                   ? 0.0f
                                   : std::min(std::chrono::duration<float>(now - last_xr_view_time_).count(), 0.25f);
        last_xr_view_time_ = now;
    }
    if (frame_delta_override_ >= 0.0f) frame_delta_seconds_ = frame_delta_override_;
    // El segundo ojo es el mismo instante: el tiempo ya avanzo con el primero.
    if (xrSecondEye()) frame_delta_seconds_ = 0.0f;
    if (!xrSecondEye()) noise_frame_ = frame_count_;

    // Los uniform buffers de este frame no estan en uso: la fence lo garantiza.
    const core::Mat4 saved_view_projection = camera_view_projection_;
    const core::Mat4 saved_previous_view_projection = previous_view_projection_;
    const core::Mat4 saved_view = camera_view_;
    const Vec3 saved_camera_position = camera_position_;
    // Con el casco en una camara, la vista principal es la del casco: la
    // ventana (el espejo) va como secundaria y no toca historias ni exposicion.
    secondary_view_ = xr_view_frame_ ? false : (!present || xr_views_active_);
    stage = TimingClock::now();
    if (!mirror_only_) {
        CR_FX_ZONE("Uniforms y cascadas");
        scene::Camera eye = camera_override_ != nullptr ? *camera_override_ : scene.camera();
        // PSX: lo que su niebla tapa del todo no se dibuja (el plano lejano recorta
        // en la GPU y en la CPU, y acorta las cascadas, como en las sondas).
        if (const float reach = psxReach(); reach > 0.0f) {
            eye.setClipPlanes(eye.nearPlane(), std::clamp(reach, eye.nearPlane() * 2.0f, std::max(eye.farPlane(), eye.nearPlane() * 2.0f)));
        }
        updateUniforms(scene, eye, current_frame_);
    }
    if (!mirror_only_) slot_xr_eye_[current_frame_] = xr_view_frame_ ? xr_view_eye_ : -1;
    // Una vista extra (Render Texture, segunda vista del editor): su tiempo de
    // GPU se suma al de la principal cuando se recoja (presupuesto).
    if (!mirror_only_) slot_budget_extra_[current_frame_] = secondary_view_;
    if (xr_view_frame_) xr_eye_recorded_ = true;
    frame_timings_.uniforms_ms += since(stage);

    device.resetFences(*fence);

    const vk::raii::CommandBuffer& cmd = freshCommands();
    presenting_ = present;
    stage = TimingClock::now();
    {
        CR_FX_ZONE("Grabar comandos");
        recordCommandBuffer(cmd, image_index, current_frame_);
    }
    frame_timings_.record_ms += since(stage);
    stage = TimingClock::now();
    presenting_ = true;
    if (!present && !xr_view_frame_) {
        // La vista principal sigue con su camara del frame anterior (en VR con
        // una camara, la principal es la del casco: se queda).
        camera_view_projection_ = saved_view_projection;
        previous_view_projection_ = saved_previous_view_projection;
        camera_view_ = saved_view;
        camera_position_ = saved_camera_position;
    }
    secondary_view_ = false;
    if (present) xr_views_active_ = false;  // el siguiente frame lo vuelve a decir

    if (!present) {
        vk::SubmitInfo view_submit{};
        const vk::CommandBuffer view_command = *cmd;
        view_submit.commandBufferCount = 1;
        view_submit.pCommandBuffers = &view_command;
        {
            const std::lock_guard queue_lock(device_.queueMutex());
            device_.graphicsQueue().submit(view_submit, *fence);
        }
        frame_timings_.submit_ms += since(stage);
        current_frame_ = (current_frame_ + 1) % kScreenFramesInFlight;
        ++frame_count_;
        return;
    }

    const vk::PipelineStageFlags wait_stage = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    const vk::Semaphore wait_semaphore = *image_available_[current_frame_];
    const vk::Semaphore signal_semaphore = *render_finished_[image_index];
    const vk::CommandBuffer command_buffer = *cmd;

    vk::SubmitInfo submit_info{};
    submit_info.waitSemaphoreCount = 1;
    submit_info.pWaitSemaphores = &wait_semaphore;
    submit_info.pWaitDstStageMask = &wait_stage;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &command_buffer;
    submit_info.signalSemaphoreCount = 1;
    submit_info.pSignalSemaphores = &signal_semaphore;
    latencyBeforeSubmit(submit_info);  // id de presentacion (Reflex) y marcas

    {
        const std::lock_guard queue_lock(device_.queueMutex());
        device_.graphicsQueue().submit(submit_info, *fence);
    }
    latencyAfterSubmit();

    const vk::SwapchainKHR swapchain = *swapchain_.handle();

    vk::PresentInfoKHR present_info{};
    present_info.waitSemaphoreCount = 1;
    present_info.pWaitSemaphores = &signal_semaphore;
    present_info.swapchainCount = 1;
    present_info.pSwapchains = &swapchain;
    present_info.pImageIndices = &image_index;
    latencyBeforePresent(present_info);  // VkPresentIdKHR, Anti-Lag 2, marcas de Reflex

    const auto present_start = TimingClock::now();
    const vk::Result present_result = [&] {
        CR_FX_ZONE("Presentar (presentKHR)");
        const std::lock_guard queue_lock(device_.queueMutex());
        return device_.presentQueue().presentKHR(present_info);
    }();
    frame_timings_.present_ms += since(present_start);
    latencyAfterPresent();

#if defined(__ANDROID__)
    // Android devuelve "suboptimo" siempre que la pantalla esta girada y la
    // imagen no va pre-rotada (la rota el compositor): rehacerla cada frame
    // no lo arregla. Se rehace si de verdad cambio el tamano (onResize).
    const bool suboptimal = false;
#else
    const bool suboptimal = present_result == vk::Result::eSuboptimalKHR;
#endif
    if (present_result == vk::Result::eErrorOutOfDateKHR || suboptimal || framebuffer_resized_) {
        recreateSwapchain();
    } else if (present_result != vk::Result::eSuccess && present_result != vk::Result::eSuboptimalKHR) {
        throw std::runtime_error("Fallo al presentar la imagen: " + vk::to_string(present_result));
    }
    frame_timings_.submit_ms += since(stage);

    current_frame_ = (current_frame_ + 1) % kScreenFramesInFlight;
    ++frame_count_;
}

// -----------------------------------------------------------------------------
// Sonda de reflexion
// -----------------------------------------------------------------------------

std::uint64_t VulkanRenderer::probeFaceInterval() const {
    if (probe_limits_.face_interval > 0) return probe_limits_.face_interval;
    switch (hardware_.tier) {
        case HardwareTier::Low: return 4;
        case HardwareTier::Medium: return 3;
        default: return kProbeFaceInterval;
    }
}

float VulkanRenderer::probeMinSeconds() const {
    if (probe_limits_.min_seconds > 0.0f) return probe_limits_.min_seconds;
    switch (hardware_.tier) {
        case HardwareTier::Low: return 2.0f;
        case HardwareTier::Medium: return 1.0f;
        default: return 0.5f;
    }
}

float VulkanRenderer::probeDrawDistance() const {
    if (probe_limits_.draw_distance > 0.0f) return probe_limits_.draw_distance;
    switch (hardware_.tier) {
        case HardwareTier::Low: return 150.0f;
        case HardwareTier::Medium: return 300.0f;
        case HardwareTier::High: return 600.0f;
        default: return 1000.0f;
    }
}

bool VulkanRenderer::probeCaptureDue(const scene::Scene& scene) {
    // Su propio reloj, desde la vez anterior (solo pasa por aqui la vista que
    // captura): frame_delta_seconds_ aun es el de la vista anterior (segundo
    // ojo o espejo de VR, la otra vista del editor: 0), asi que el tiempo
    // minimo no pasaba nunca y la camara parecia siempre parada.
    // (Con el paso fijo del modo cine, ese: las grabaciones salen iguales.)
    const auto now = std::chrono::steady_clock::now();
    float dt = probe_last_time_.time_since_epoch().count() == 0
                   ? 0.0f
                   : std::min(std::chrono::duration<float>(now - probe_last_time_).count(), 0.25f);
    if (frame_delta_override_ >= 0.0f) dt = frame_delta_override_;
    probe_last_time_ = now;
    probe_since_capture_ += dt;
    // Hacen falta los mapas de sombra locales y la imagen HDR de un frame ya
    // dibujado (se leen tal cual en la captura).
    // Con trazado de rayos la sonda no hace falta: nada de capturas.
    // Ni con el atlas de lightmaps aun subiendose (uploadLightmaps, 1-2
    // frames): la sonda saldria sin ellos y la firma de la luz no cambia al
    // llegar, asi que se quedaba asi hasta moverse.
    if (!probe_enabled_ || simpleLighting() || rayTracingActive() || !scene_history_valid_ ||  // UNLIT, PSX
        !local_shadow_layout_ready_ || pending_lightmap_atlas_) {
        return false;
    }

    // VR: la cabeza (centro de los ojos), no la camara del editor.
    const scene::Camera& view = xr_view_frame_ && shadow_camera_override_ != nullptr ? *shadow_camera_override_
                                : xr_view_frame_ && camera_override_ != nullptr     ? *camera_override_
                                                                                    : scene.camera();
    const Vec3 position = view.position();
    const float speed = dt > 0.0f ? core::length(position - probe_last_camera_) / dt : 0.0f;
    probe_last_camera_ = position;
    // Cuanto lleva despacio. Al darse la vuelta la velocidad pasa por cero unos
    // frames, y eso no es pararse: se capturaba en el punto de la vuelta (fuera)
    // y al volver a entrar la habitacion seguia con esa sonda.
    probe_slow_seconds_ = speed < kProbeSlowSpeed ? probe_slow_seconds_ + dt : 0.0f;
    probe_still_seconds_ = speed < kProbeStillSpeed ? probe_still_seconds_ + dt : 0.0f;

    // La camara se ha ido a donde la sonda no ve (el otro lado de una puerta,
    // otra habitacion): se recaptura ya, aunque no se pare, y mientras tanto
    // el cubo pierde la confianza (su luz y sus reflejos son de otro sitio).
    // Antes, al salir de una habitacion y volver andando, la habitacion se
    // iluminaba con la sonda capturada fuera (mas oscura) hasta que el jugador
    // se paraba, y entonces volvia todo de golpe en un momento cualquiera.
    // (Mientras se captura o se funde la que la sustituye no baja: aun no se
    // puede capturar otra, y de la vieja se pasa a la nueva con el fundido,
    // sin un rato de solo cielo entre las dos.)
    // El cubo actual se pierde con margen; para pasar al otro (o recapturar
    // entre los dos), el otro tiene que verla sin margen y con una ventana mas
    // estrecha (un texel menos alrededor): en el limite de lo que ve un cubo
    // (el canto de una puerta), la camara iba y venia de uno a otro.
    const auto sees = [&](std::uint32_t cube, float& away, bool strict) {
        const Vec3 offset = position - probe_centers_[cube];
        away = core::length(offset);
        if (away <= kProbeLostMinDistance) return true;
        const float seen = ReflectionProbe::distanceToward(probe_distances_[cube], offset.x, offset.y, offset.z,
                                                           strict ? 1 : 2);
        if (seen <= 0.0f) return true;
        return strict ? away <= seen : away <= seen * 1.05f + kProbeLostMargin;
    };
    bool lost = false;
    float away = 0.0f;
    float trust_before = 1.0f;
    if (probe_ready_) {
        lost = !sees(probe_cube_, away, false);
        float& trust = probe_trust_[probe_cube_];
        trust_before = trust;
        const float step = dt / kProbeTrustSeconds;
        const bool replacing = probe_face_ >= 0 || probe_fade_ < 1.0f;
        trust = lost ? std::max(trust - (replacing ? 0.0f : step), 0.0f) : std::min(trust + step, 1.0f);
    }

    const Vec3 to_light = -core::normalize(scene.lights().sun.direction);
    std::vector<float> signature = lightingSignature(scene);

    // Volver a la captura anterior (el otro cubo, que se conserva) si la camara
    // ha vuelto a su lado y la luz no ha cambiado: el otro la ve y esta mas
    // cerca de su centro, o el actual ya no la ve (si no, se capturaba en la
    // puerta encima del otro). Sin capturar nada: al salir de una habitacion y
    // volver a entrar (aunque sea por la misma puerta) la habitacion recupera
    // su propia sonda con un fundido. No uno de muy atras: se perderia enseguida.
    // Tras volver porque el actual la perdio, no se vuelve a el solo por estar
    // mas cerca hasta alejarse de alli: moviendose de lado junto al canto de
    // la puerta, la habitacion pasaba de un cubo al otro una y otra vez.
    if (probe_ready_ && probe_face_ < 0) {
        const std::uint32_t other = 1 - probe_cube_;
        float away_other = 0.0f;
        const bool usable = !probe_distances_[other].empty() && sees(other, away_other, true) &&
                            core::dot(to_light, probe_cube_sun_[other]) >= kProbeLightCos &&
                            !signatureChanged(signature, probe_cube_signature_[other], kProbeLightChange);
        const bool closer = away_other + kProbeLostMinDistance < away &&
                            (!probe_lost_swap_valid_ ||
                             core::length(position - probe_lost_swap_position_) > kProbeLostMinDistance);
        const bool better = closer ||
                            (lost && away_other < kProbeFarDistance && away_other < away + kProbeMoveDistance);
        if (usable && better) {
            if (lost) {
                probe_lost_swap_position_ = position;
                probe_lost_swap_valid_ = true;
                // Lo que bajo la confianza este frame no cuenta: ya se sustituye.
                probe_trust_[probe_cube_] = trust_before;
            } else {
                // Por estar mas cerca: lo recordado era del cambio anterior (si
                // no, al volver a entrar por la misma puerta se esperaba a perder
                // la camara).
                probe_lost_swap_valid_ = false;
            }
            // A mitad de un fundido se invierte: el peso de cada cubo no cambia.
            const bool fading = probe_fade_ < 1.0f;
            probe_cube_ = other;
            probe_fade_ = fading ? 1.0f - probe_fade_ : 0.0f;
            probe_position_ = probe_centers_[other];
            probe_sun_ = probe_cube_sun_[other];
            probe_signature_ = probe_cube_signature_[other];
            if (!fading) probe_trust_[other] = 1.0f;  // (su peso empieza en 0)
            return false;
        }
    }

    // La ultima cara aun en la GPU (finishProbeCapture): ni otra cara ni
    // otra captura hasta recoger esta.
    if (probe_finish_pending_) return false;
    // Una cara cada pocos frames, y ninguna captura nueva hasta que la
    // anterior termine de fundirse (se escribira en el cubo que sale).
    if (frame_count_ < probe_next_face_frame_ || (probe_face_ < 0 && probe_fade_ < 1.0f)) {
        return false;
    }
    // Captura a medias. Si la luz cambia mientras, queda marcada: sus caras
    // mezclan dos luces (captureProbeFace).
    if (probe_face_ >= 0) {
        if (core::dot(to_light, probe_capture_sun_) < kProbeLightCos ||
            signatureChanged(signature, probe_capture_signature_, kProbeLightChange)) {
            probe_capture_mixed_ = true;
        }
        // Mezclada y a punto de dibujar la ultima cara (la 5): se empieza otra
        // vez, una sola, con la luz de ahora. Las caras van a un cubo aparte y
        // el de destino solo se escribe al final, asi que el otro cubo sigue
        // intacto; terminarla obligaba a recapturar despues, y esa captura caia
        // en el cubo de la habitacion de la que se acababa de salir. Si vuelve
        // a mezclarse, o la anterior ya salio mezclada (una luz que parpadea),
        // se termina igual: si no, no acabaria nunca.
        if (probe_capture_mixed_ && probe_face_ == 5 && !probe_capture_restarted_ && !probe_last_capture_mixed_) {
            probe_capture_restarted_ = true;
            probe_capture_mixed_ = false;
            probe_face_ = 0;
            probe_since_capture_ = 0.0f;
            probe_capture_position_ = position;
            probe_capture_sun_ = to_light;
            probe_capture_signature_ = std::move(signature);
        }
        return true;
    }
    // Tiempo minimo entre capturas completas (render.probe.MinSeconds): al
    // correr o con el ciclo de dia se recapturaba sin parar (cada cara, un
    // frame entero de mas). La primera captura no espera, ni (con el valor del
    // nivel de la GPU) la de una camara que se ha ido a donde la sonda no ve:
    // a esa ya la limita el fundido. Con la CVar puesta a mano, tambien espera.
    if (probe_ready_ && (!lost || probe_limits_.min_seconds > 0.0f) &&
        probe_since_capture_ < probeMinSeconds()) {
        return false;
    }

    const float moved = core::length(position - probe_position_);
    // Parado entre dos capturas (p. ej. la de fuera, junto a la puerta, y la
    // de la habitacion: las dos ven la camara): volver al otro cubo pide 1 m
    // de ventaja y la parada normal kProbeMoveDistance, asi que la habitacion
    // seguia con la sonda de fuera hasta adentrarse o pararse lejos.
    bool between = false;
    if (probe_ready_ && probe_still_seconds_ >= kProbeStopSeconds && moved > kProbeBetweenDistance) {
        const std::uint32_t other = 1 - probe_cube_;
        float away_other = 0.0f;
        between = !probe_distances_[other].empty() && sees(other, away_other, true) &&
                  away_other < moved + kProbeBetweenDistance;
    }
    const bool due = !probe_ready_ || lost || between || core::dot(to_light, probe_sun_) < kProbeLightCos ||
                     signatureChanged(signature, probe_signature_, kProbeLightChange) ||
                     moved > kProbeFarDistance ||
                     (moved > kProbeMoveDistance && probe_slow_seconds_ >= kProbeStopSeconds);
    if (!due) {
        return false;
    }

    // Lo que bajo la confianza este frame no cuenta: ya se esta sustituyendo.
    if (lost) probe_trust_[probe_cube_] = trust_before;
    probe_face_ = 0;
    probe_capture_mixed_ = false;
    probe_capture_restarted_ = false;
    probe_since_capture_ = 0.0f;
    probe_capture_position_ = position;
    probe_capture_sun_ = to_light;
    probe_capture_signature_ = std::move(signature);
    return true;
}

std::vector<float> VulkanRenderer::lightingSignature(const scene::Scene& scene) const {
    const scene::LightSet& lights = scene.lights();
    std::vector<float> signature;
    // Solo las principales (las mas cercanas, las que van en GpuLights): con
    // cientos de luces por clusteres la firma de cada frame seria de miles de
    // numeros, y las lejanas apenas cambian lo que ve la sonda.
    const std::size_t point_total = std::min<std::size_t>(lights.points.size(), scene::kMaxPointLights);
    const std::size_t spot_total = std::min<std::size_t>(lights.spots.size(), scene::kMaxSpotLights);
    signature.reserve(16 + point_total * 8 + spot_total * 12);

    const auto add = [&](const Vec3& v) {
        signature.push_back(v.x);
        signature.push_back(v.y);
        signature.push_back(v.z);
    };

    add(lights.sun.color * lights.sun.intensity);
    add(lights.ambient.color * lights.ambient.intensity);
    signature.push_back(lights.sky.daylight);
    signature.push_back(lights.sky.twilight);
    for (std::size_t i = 0; i < point_total; ++i) {
        const scene::PointLight& light = lights.points[i];
        add(light.position);
        add(light.color * light.intensity);
        signature.push_back(light.range);
    }
    for (std::size_t i = 0; i < spot_total; ++i) {
        const scene::SpotLight& light = lights.spots[i];
        add(light.position);
        add(light.direction);
        add(light.color * (light.enabled ? light.intensity : 0.0f));
        signature.push_back(light.range);
        signature.push_back(light.outer_angle);
    }
    // Interruptores que cambian lo que se ve (y por tanto lo que se refleja
    // y rebota).
    signature.push_back(shadows_enabled_ ? 1.0f : 0.0f);
    signature.push_back(sun_shadows_ ? 1.0f : 0.0f);
    signature.push_back(post_.global_illumination ? 1.0f : 0.0f);
    signature.push_back(post_.ambient_occlusion ? 1.0f : 0.0f);
    signature.push_back(clouds_enabled_ && clouds_allowed_ ? 1.0f : 0.0f);
    // Lo que ve la sonda (RM2-capas): su mascara de capas y las de los bloques y
    // la vegetacion (scene::appendLayerSignature: de 4 en 4 bits, para que
    // cualquier capa cuente como cambio con la tolerancia relativa). Del
    // terreno, la revision de sus capas (sube cuando alguno cambia de capas).
    for (const std::uint32_t mask : {scene.camera().reflectionMask(), voxel_layers_, foliage_layers_,
                                     terrain_pass_.layersRevision()}) {
        scene::appendLayerSignature(signature, mask);
    }
    return signature;
}

void VulkanRenderer::captureProbeFace(const scene::Scene& scene) {
    // Hacia donde mira cada cara del cubo y que queda arriba en su imagen
    // (orden y convencion de Vulkan: +X, -X, +Y, -Y, +Z, -Z).
    const std::array<std::pair<Vec3, Vec3>, 6> faces = {{
        {Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f}},
        {Vec3{-1.0f, 0.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f}},
        {Vec3{0.0f, 1.0f, 0.0f}, Vec3{0.0f, 0.0f, -1.0f}},
        {Vec3{0.0f, -1.0f, 0.0f}, Vec3{0.0f, 0.0f, 1.0f}},
        {Vec3{0.0f, 0.0f, 1.0f}, Vec3{0.0f, 1.0f, 0.0f}},
        {Vec3{0.0f, 0.0f, -1.0f}, Vec3{0.0f, 1.0f, 0.0f}},
    }};

    const auto face = static_cast<std::uint32_t>(probe_face_);
    const vk::Extent2D extent = render_extent_;

    // Se dibuja con la resolucion de la pantalla y 90 grados en su lado
    // corto: el cuadrado central es exactamente la cara del cubo.
    scene::Camera camera = scene.camera();
    camera.setPosition(probe_capture_position_);
    camera.setOrientation(faces[face].first, faces[face].second);
    const float aspect = static_cast<float>(extent.width) / static_cast<float>(extent.height);
    camera.setAspectRatio(aspect);
    camera.setFovY(extent.width >= extent.height ? core::kPi * 0.5f
                                                 : 2.0f * std::atan(1.0f / aspect));
    // Distancia de dibujo de la captura (render.probe.DrawDistance): el plano
    // lejano recorta los clusteres en la GPU, los actores, los trozos del
    // terreno y acorta las cascadas de sombra. Mas alla queda cielo. Con un
    // TerrainGrid grande, lo lejano era casi todo el coste de cada cara.
    camera.setClipPlanes(camera.nearPlane(), std::min(camera.farPlane(), probeDrawDistance()));
    const std::uint32_t side = std::min(extent.width, extent.height);
    const vk::Rect2D square{
        vk::Offset2D{static_cast<std::int32_t>((extent.width - side) / 2),
                     static_cast<std::int32_t>((extent.height - side) / 2)},
        vk::Extent2D{side, side}};

    // La camara de la cara no debe quedar como "frame anterior" del SSR y la
    // GI del frame de pantalla.
    const core::Mat4 view_projection = camera_view_projection_;
    const core::Mat4 previous_view_projection = previous_view_projection_;

    // Su propio hueco de frame (kProbeFrameSlot): ni comparte buffers con el
    // frame de pantalla que viene detras ni hay que esperarla al acabar. Su
    // fence es la de la cara anterior (ya terminada: van con varios frames
    // entre medias).
    const std::uint32_t screen_frame = current_frame_;
    current_frame_ = kProbeFrameSlot;
    const vk::raii::Fence& fence = in_flight_fences_[current_frame_];
    device_.waitFence(*fence, "captura de la sonda de reflexion");
    // Lo que el frame de pantalla hace al reutilizar su hueco.
    if (current_frame_ < surface_param_used_.size()) surface_param_used_[current_frame_] = 0;
    if ((decal_sets_dirty_ & (1u << current_frame_)) != 0) {
        writeDecalTextureDescriptors(static_cast<int>(current_frame_));
        decal_sets_dirty_ &= ~(1u << current_frame_);
    }
    refreshLightmapSet(current_frame_);
    // Los actores de este frame (updateActors los acaba de preparar para el
    // hueco de pantalla) a los buffers de este hueco: clusteres del culling,
    // huesos y lightmaps. Sin el registro de movimiento ni la histeresis:
    // eso es de la vista principal y ya se hizo.
    {
        const std::uint32_t slot_count = draw_slot_count_;
        gpu_culling_.setClusters(device_, current_frame_, gpu_clusters_,
                                 static_cast<std::uint32_t>(draw_batches_.size()), slot_count, camera_buffers_);
        if (!bone_staging_.empty()) {
            ensureBoneCapacity(current_frame_, bone_staging_.size());
            bone_buffers_[current_frame_].write(bone_staging_.data(), sizeof(core::Mat4) * bone_staging_.size());
            writeLightmapRecords(scene, current_frame_);
            writeMorphFrame(current_frame_);
        }
    }

    capturing_ = true;
    // Capas que ve la sonda (RM2-capas, Camera::reflectionMask: la culling mask
    // de la camara si no tiene una propia). Otra que la de los actores de este
    // frame: el escenario va por drawCpuActors (layer_override_).
    view_layers_ = scene.camera().reflectionMask();
    layer_override_ = view_layers_ != actor_view_layers_;
    updateUniforms(scene, camera, current_frame_);
    // Trozos del terreno vistos desde la cara (antes se dibujaban los de la
    // camara de pantalla: a las caras de detras les faltaba el suelo y las
    // de delante pintaban todo lo lejano). render.probe.Terrain = false: sin
    // terreno. El prepare() del frame de pantalla los vuelve a elegir.
    terrain_pass_.prepareView(current_frame_, probe_capture_position_, camera_view_projection_, probe_limits_.terrain);

    device_.handle().resetFences(*fence);

    const vk::raii::CommandBuffer& cmd = freshCommands();
    cmd.begin(vk::CommandBufferBeginInfo{});

    // Vegetacion: recorte desde la cara (sus sombras y su G-buffer se dibujan
    // abajo). Antes la captura dibujaba con los comandos indirectos que habia
    // en el buffer de este hueco; justo despues de adoptar instancias nuevas
    // (pollAsync, al empezar el frame) era un buffer recien creado, sin
    // escribir: indices e instancias basura, lectura fuera de la memoria y
    // ErrorDeviceLost (cramion_stream_bench --rt 0, con dos bloques de celdas
    // de Ashbound). Sin avanzar el viento ni contar en las estadisticas.
    foliage_pass_.recordCull(cmd, current_frame_, probe_capture_position_, camera_view_projection_, 0.0f,
                             /*update_stats=*/false);
    recordFoliageShadowCull(cmd, current_frame_, /*update_stats=*/false);

    recordShadowPass(cmd, current_frame_);
    recordSkyLutPass(cmd);
    recordGeometryPass(cmd, current_frame_);
    recordSsaoPass(cmd, current_frame_);
    recordCloudPass(cmd, current_frame_);
    recordSsgiPass(cmd, current_frame_);
    recordSsrPass(cmd, current_frame_);
    recordLightingPass(cmd, current_frame_, probe_capture_);

    pipelineBarrier(cmd, colorBarrier(*probe_capture_.handle(),
                                      vk::ImageLayout::eColorAttachmentOptimal,
                                      vk::ImageLayout::eTransferSrcOptimal,
                                      vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                      vk::AccessFlagBits2::eColorAttachmentWrite,
                                      vk::PipelineStageFlagBits2::eBlit,
                                      vk::AccessFlagBits2::eTransferRead));
    reflection_probe_.recordFaceCopy(cmd, *probe_capture_.handle(), square, face);

    // La captura nueva va al cubo que no se esta mostrando (a la primera,
    // al 0).
    const bool last_face = face + 1 == faces.size();
    const std::uint32_t target_cube = probe_ready_ ? 1 - probe_cube_ : 0;
    if (last_face) {
        reflection_probe_.recordPrefilter(cmd, target_cube);
        // Lo que ve (distancias), a la CPU: probeCaptureDue sabe asi si la
        // camara se va a donde esta sonda no ve.
        reflection_probe_.recordDistanceReadback(cmd, target_cube);
    }

    cmd.end();

    const vk::CommandBuffer command_buffer = *cmd;
    vk::SubmitInfo submit_info{};
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &command_buffer;
    {
        const std::lock_guard queue_lock(device_.queueMutex());
        device_.graphicsQueue().submit(submit_info, *fence);
    }

    // Sin esperarla: la GPU la hace antes que el frame de pantalla (misma
    // cola). Lo que la CPU lee de la ultima cara (distancias) y el cambio de
    // cubo, en finishProbeCapture cuando su fence ya se haya cumplido.
    current_frame_ = screen_frame;
    capturing_ = false;
    view_layers_ = actor_view_layers_;  // (la de la vista de pantalla, RM2-capas)
    layer_override_ = false;
    camera_view_projection_ = view_projection;
    previous_view_projection_ = previous_view_projection;
    probe_next_face_frame_ = frame_count_ + probeFaceInterval();

    if (last_face) {
        // probe_face_ se queda en la ultima mientras tanto: para
        // probeCaptureDue es una captura en curso (no empieza otra ni cambia
        // de cubo).
        probe_finish_pending_ = true;
        probe_finish_cube_ = target_cube;
    } else {
        ++probe_face_;
    }
}

void VulkanRenderer::finishProbeCapture() {
    if (!probe_finish_pending_) return;
    const vk::raii::Fence& fence = in_flight_fences_[kProbeFrameSlot];
    if (fence.getStatus() != vk::Result::eSuccess) return;
    probe_finish_pending_ = false;
    const std::uint32_t target_cube = probe_finish_cube_;
    // Con una captura anterior, se funde desde ella; la primera entra
    // de golpe (antes solo habia cielo).
    probe_fade_ = probe_ready_ ? 0.0f : 1.0f;
    probe_cube_ = target_cube;
    probe_centers_[target_cube] = probe_capture_position_;
    // (Su fence, ya cumplida, garantiza que la copia termino.)
    reflection_probe_.readDistances(probe_distances_[target_cube]);
    probe_trust_[target_cube] = 1.0f;  // capturado donde esta la camara
    probe_cube_sun_[target_cube] = probe_capture_sun_;
    probe_cube_signature_[target_cube] = probe_capture_signature_;
    // La luz cambio a mitad de captura (probeCaptureDue lo mira en cada
    // cara): sus caras mezclan dos luces. Se usa hasta recapturar, aunque
    // la luz vuelva a ser la de antes (firma vacia: nunca coincide), y no
    // se vuelve a el.
    if (probe_capture_mixed_) {
        probe_cube_signature_[target_cube].clear();
    }
    probe_ready_ = true;
    probe_position_ = probe_capture_position_;
    probe_sun_ = probe_capture_sun_;
    probe_signature_ = probe_capture_signature_;
    if (probe_capture_mixed_) {
        probe_signature_.clear();
    }
    probe_last_capture_mixed_ = probe_capture_mixed_;
    probe_lost_swap_valid_ = false;  // era entre el cubo que se acaba de sustituir y este
    probe_face_ = -1;
}

void VulkanRenderer::markPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const char* name) {
    const auto now = std::chrono::steady_clock::now();
    const float ms = std::chrono::duration<float, std::milli>(now - pass_start_).count();
    core::cpuZoneRecord(name, pass_start_, now);  // el pase en el perfilador de CPU (Insights)
    pass_start_ = now;
    bool found = false;
    for (auto& [pass, total] : frame_timings_.passes) {
        if (pass == name) {
            total += ms;
            found = true;
        }
    }
    if (!found) frame_timings_.passes.emplace_back(name, ms);
    gpu_profiler_.mark(cmd, frame_index, name);
    // (Los nombres son literales o static: viven lo que el programa, como pide la marca.)
    if (device_.checkpointsEnabled()) cmd.setCheckpointNV(*name);  // (&*name == name: la marca es el puntero al texto)
    // Con la validacion (VK_EXT_debug_utils): una etiqueta al final de cada
    // pase, que ven RenderDoc, Nsight y los mensajes de la validacion. Se marca
    // el final porque markPass va detras del pase (su nombre se sabe entonces).
    if (device_.debugLabelsEnabled()) {
        vk::DebugUtilsLabelEXT label{};
        label.pLabelName = name;
        cmd.insertDebugUtilsLabelEXT(label);
    }
}

void VulkanRenderer::markDetail(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, const char* name) {
    if (gpu_detail_) gpu_profiler_.mark(cmd, frame_index, name);
    if (device_.checkpointsEnabled()) cmd.setCheckpointNV(*name);
}

void VulkanRenderer::recordCommandBuffer(const vk::raii::CommandBuffer& cmd,
                                         std::uint32_t image_index, std::uint32_t frame_index) {
    cmd.begin(vk::CommandBufferBeginInfo{});
    if (mirror_only_) {
        // Espejo de VR: la imagen del casco (sigue en ldr_color_) a la vista y
        // a la ventana. Sin medir (el hueco guarda los tiempos del ojo).
        recordViewCopy(cmd);
        if (presenting_) recordPostProcessPass(cmd, image_index);
        cmd.end();
        mirror_only_ = false;
        return;
    }
    gpu_profiler_.begin(cmd, frame_index);
    pass_start_ = std::chrono::steady_clock::now();
    output_depth_ready_ = false;
    selectPipeline();  // antes de preparar el terreno: cada pasada, con las del suyo
    // Video: los frames pendientes a sus texturas, en el primer frame que se
    // graba (de la pantalla o de una Render Texture) y antes de que nadie las
    // lea en este command buffer (tambien la UI en el mundo, que las muestra).
    if (video_textures_.hasPending()) {
        recordVideoUploads(cmd, frame_index);
        markPass(cmd, frame_index, "Video (subidas)");
    }
    // UI en el mundo: sus texturas, una vez por frame (la primera vista).
    if (world_ui_pass_.needsPaint() && !capturing_) {
        world_ui_pass_.recordPaint(device_, cmd, frame_index);
        markPass(cmd, frame_index, "UI en el mundo (texturas)");
    }

    // Los clusteres de escenario los cuenta la GPU (frame reciente); los
    // animados se suman al dibujarlos.
    visible_submeshes_ = gpu_visible_submeshes_;
    shadow_submeshes_ = 0;
    last_shadow_draw_calls_ = shadow_draw_calls_;
    shadow_draw_calls_ = 0;
    total_submeshes_ = 0;
    if (actor_lists_persistent_) {
        total_submeshes_ = persistentActorStats().submeshes;  // (las lleva contadas)
    } else {
        for (const ActorDraw& draw : actor_draws_) {
            total_submeshes_ +=
                static_cast<std::uint32_t>(skinned_models_[draw.model].submeshes().size());
        }
    }

    // Terrenos: lo esculpido/pintado desde el frame anterior, y sus trozos
    // (LOD) para este frame (antes de las sombras, que tambien los dibujan).
    if (terrain_pass_.recordUploads(cmd, frame_index)) {
        local_static_dirty_ = true;
        path_tracing_reset_ = true;
    }
    terrain_pass_.prepare(frame_index, camera_position_, camera_view_projection_);
    // Formas de mezcla: los vertices deformados de este frame, antes de
    // rt_skin.comp y de todo lo que dibuja actores.
    recordMorph(cmd, frame_index);
    // Escena de rayos: terreno esculpido, BLAS rehechas y la TLAS de este
    // frame (en la GPU, sin pararla).
    if (ray_tracing_.sceneBuilt()) {
        ray_tracing_.recordUpdates(cmd, frame_index,
                                   [&](const char* part) { markPass(cmd, frame_index, part); });
    }
    markPass(cmd, frame_index, "Escena de rayos");
    // Hierba: las briznas visibles de este frame (compute). En las capturas
    // aisladas (sondas, Render Textures) no avanza el reloj del viento.
    terrain_pass_.setGrassCrowns(foliage_pass_.origin(), foliage_pass_.canopySpecies());
    terrain_pass_.recordGrassCull(cmd, frame_index, camera_position_, camera_view_projection_,
                                  isolated() ? 0.0f : frame_delta_seconds_);
    markPass(cmd, frame_index, "Recorte de plantas");
    // Voxeles: secciones rehechas (romper/poner bloques) y las visibles.
    if (voxel_pass_.recordUploads(cmd, frame_index)) {
        staticGeometryChanged();
        rain_map_voxels_dirty_ = true;
    }
    voxel_pass_.setFaceCulling(!camera_orthographic_);
    // UNLIT, PSX: los bloques en su calidad minima (sin relieve ni normal map: su luz no los usa).
    voxel_pass_.setLowQuality((mobile_level_ >= 0 && mobile_level_ <= 1) || simpleLighting());
    voxel_pass_.setLowestQuality(mobile_level_ == 0 || simpleLighting());
    // TESELADO: relieve teselado de los bloques cercanos; nunca en el perfil movil. Si cambia lo que proyectan
    // las sombras (el empuje de voxel.vert), se redibujan las guardadas y el mapa de lluvia.
    if (voxel_pass_.setTessellation(voxel_tess_enabled_ && mobile_level_ < 0 && !simpleLighting(), voxel_tess_distance_, voxel_tess_depth_,
                                    voxel_tess_density_)) {
        staticGeometryChanged();
        rain_map_voxels_dirty_ = true;
    }
    voxel_pass_.prepare(frame_index, camera_position_, camera_view_projection_);
    // Ocupacion de los bloques para los rayos (sombras, GI, reflejos: los
    // voxeles no estan en la TLAS). Una vez por frame, con la vista principal.
    if (ray_tracing_.sceneBuilt() && !isolated() && !xrSecondEye()) {
        voxel_pass_.recordOccupancy(cmd, frame_index, camera_position_);
        const VoxelOccupancy& occupancy = voxel_pass_.occupancy();
        if (occupancy.ready()) {
            ray_tracing_.setVoxelGrid(*occupancy.infoBuffer().handle(), *occupancy.cellBuffer().handle());
        }
    }
    // Vegetacion: recorte y niveles de detalle en la GPU (antes de las sombras).
    foliage_pass_.setWireframe(drawModeNow() == SceneDrawMode::Wireframe && device_.fillModeNonSolidSupported());
    foliage_pass_.recordCull(cmd, frame_index, camera_position_, camera_view_projection_, frame_delta_seconds_);
    if (!xrSecondEye()) recordFoliageShadowCull(cmd, frame_index, /*update_stats=*/!isolated());
    markPass(cmd, frame_index, "Recorte de arboles");
    water_pass_.setLowQuality(liteLighting() || simpleLighting());  // F2-7: SSR del agua mas corto en Baja
    // Movil en Baja: agua sencilla (sin reflejos por pantalla, detalle fino, ondas ni causticas). UNLIT y PSX: tambien.
    water_pass_.setLowestQuality(mobile_level_ == 0 || simpleLighting());
    water_pass_.setCamera(camera_position_, -Vec3{camera_view_.m[0][2], camera_view_.m[1][2], camera_view_.m[2][2]},
                          camera_view_projection_, !isolated() && !xrSecondEye());
    // Si se ve agua lo decide la GPU en este mismo cuadro (WaterSight.h). Solo en
    // la vista principal: las demas la dibujan siempre.
    // (Lloviendo se dibuja siempre: la lluvia necesita la profundidad con el agua.)
    const bool falling = precipitation_.rain > 0.001f || precipitation_.snow > 0.001f;
    const bool sight = water_sight_on_ && !falling && water_sight_.ready() && !isolated() && !capturing_ && !xr_view_frame_ &&
                       !water_pass_.empty();
    if (sight) water_sight_.start(cmd, frame_index);
    if (!isolated() && !xrSecondEye()) water_pass_.setUnseen(sight && water_sight_.hidden());
    water_pass_.setRain(std::clamp(precipitation_.rain * std::min(precipitation_.density, 1.0f), 0.0f, 1.0f));
    water_pass_.prepare(frame_index);
    const float pixel = 2.0f / std::max(std::abs(camera_projection_.m[1][1]) * static_cast<float>(render_extent_.height), 1.0e-6f);
    const bool flat = camera_projection_.m[2][3] == 0.0f;
    water_sighted_ = sight && water_pass_.sightPlaces(view_layers_, flat ? 0.0f : pixel, flat ? pixel : 0.0f, water_places_);
    // Oceano FFT: el oleaje de este frame (compute + mipmaps), una vez por
    // frame; las vistas aisladas usan el ultimo.
    if (!isolated() && !xrSecondEye() && !water_pass_.empty()) {
        water_pass_.recordSimulation(cmd, frame_index);
        markPass(cmd, frame_index, "Simulacion del agua");
    }
    // Liquidos: los subpasos de este frame (compute; una vez por frame).
    recordFluidPrepare(cmd, frame_index);
    if (fire_volumes_.simulating()) {
        markPass(cmd, frame_index, "Preparacion: fluidos");
        fire_volumes_.recordSimulation(cmd, frame_index);
        markPass(cmd, frame_index, "Fuego: simulacion");
    }
    // Todo lo de arriba (terreno, escena de rayos, hierba, vegetacion, oceano,
    // liquidos) con su propia marca: antes se cobraba a las sombras y el
    // presupuesto bajaba el detalle de sombras por culpa del compute.
    markPass(cmd, frame_index, "Preparacion (compute)");

    // Mapa de lluvia, si este cuadro le toca (placeRainMap).
    if (rain_map_due_) {
        recordRainMap(cmd, frame_index);
        markPass(cmd, frame_index, "Mapa de lluvia");
    }
    // VR, segundo ojo: las sombras, el cielo y el IBL de este frame ya los
    // dibujo el primero (mismas imagenes, misma cola).
    if (!xrSecondEye()) {
        recordShadowPass(cmd, frame_index);
        markPass(cmd, frame_index, "Sombras (cascadas)");
        if (!isolated()) {
            terrain_pass_.recordPlantShadow(cmd, frame_index, skin_sets_[frame_index]);
            markPass(cmd, frame_index, "Sombra de las plantas");
        }
        recordFarShadows(cmd, frame_index);
        recordLocalShadowPass(cmd, frame_index);
        markPass(cmd, frame_index, "Sombras locales");
        recordSkyLutPass(cmd);
        markPass(cmd, frame_index, "Cielo + IBL");
    }
    fire_pass_.recordUpload(cmd, frame_index);  // mapa de quemado antes de la geometria
    if (device_.checkpointsEnabled()) cmd.setCheckpointNV(*"Mapa de quemado");
    fire_volumes_.recordLight(cmd, frame_index);  // con las sombras y el cielo de este cuadro
    if (fire_volumes_.visible()) markPass(cmd, frame_index, "Fuego: luz");
    if (!water_pass_.empty() && !isolated() && !xrSecondEye()) {
        recordWaterField(cmd, frame_index);
        markPass(cmd, frame_index, "Agua: fondo y ondas");
    }
    if (sky_map_redraw_ && !isolated() && !xrSecondEye()) {
        recordSkyMap(cmd, frame_index);
        // Aparte de la geometria: se rehace de vez en cuando y la iluminacion
        // ligera lo quita (palanca Lighting).
        markPass(cmd, frame_index, "Oclusion del cielo");
    }
    recordGeometryPass(cmd, frame_index);
    recordDrawnReport(cmd);
    recordWaterWet(cmd, frame_index);
    recordFluidWet(cmd, frame_index);
    markPass(cmd, frame_index, "Geometria + culling");
    recordSsaoPass(cmd, frame_index);
    markPass(cmd, frame_index, "SSAO");
    if (water_sighted_) {
        water_sight_.look(cmd, frame_index, water_places_);
        markDetail(cmd, frame_index, "Agua: se ve");
    }
    recordCloudPass(cmd, frame_index);
    markPass(cmd, frame_index, "Nubes");
    recordSsgiPass(cmd, frame_index);
    markPass(cmd, frame_index, "GI");
    recordSsrPass(cmd, frame_index);
    markPass(cmd, frame_index, "Reflejos");
    if (recordCoatReflections(cmd, frame_index)) markPass(cmd, frame_index, "Reflejos del barniz");
    recordRtShadowPass(cmd, frame_index);
    if (rt_shadows_this_frame_) markPass(cmd, frame_index, "Sombras por rayos");
    recordPathTraceRealtimePass(cmd, frame_index);
    if (rr_guides_this_frame_) markPass(cmd, frame_index, "Path tracing (tiempo real)");
    // Detras de los rayos: con el path tracing en tiempo real, cuanto cielo ve
    // el aire de un interior sale de lo que acaban de trazar.
    recordVolumetricPass(cmd, frame_index);
    markPass(cmd, frame_index, "Volumetrica");
    fire_volumes_.recordTrace(cmd, frame_index);
    if (fire_volumes_.visible()) markPass(cmd, frame_index, "Fuego: rayos");
    recordLightingPass(cmd, frame_index, scene_color_);
    markPass(cmd, frame_index, "Iluminacion");
    recordPathTracePass(cmd, frame_index);
    markPass(cmd, frame_index, "Path tracing");
    const bool wire_only = drawModeNow() == SceneDrawMode::Wireframe;
    // Antes de todo lo transparente: el vidrio y el agua lo refractan, y lo que
    // queda detras lo lee (transparent_fog_common.glsl).
    if (fire_volumes_.visible() && !capturing_ && !wire_only) {
        recordFireComposite(cmd, frame_index);
        markPass(cmd, frame_index, "Fuego y humo");
    }
    // v3-transparentes: con render.TransparentSort el vidrio, los sprites, las
    // particulas y los VFX van juntos y ordenados, tras el agua y los liquidos
    // (recordSortedTransparents, VulkanRendererTransparents.cpp).
    const bool sorted_transparents = transparent_sort_ && !capturing_ && !wire_only;
    if (!sorted_transparents && !wire_only && (debug_skip_ & 64u) == 0) recordGlassPass(cmd, frame_index);
    // El vidrio con su marca justo detras (antes iba despues del agua: el
    // vidrio se cobraba al agua y "Vidrio" medio 0).
    markPass(cmd, frame_index, "Vidrio");
    water_depth_drawn_ = false;
    if (!water_pass_.empty() && !capturing_ && !wire_only && (debug_skip_ & 64u) == 0) {
        recordWaterPass(cmd, frame_index);
        markPass(cmd, frame_index, "Agua");
    }
    if (fluid_pass_.active() && !capturing_ && !wire_only) {
        recordFluidPass(cmd, frame_index);
        markPass(cmd, frame_index, "Liquidos");
    }
    if (!sorted_transparents && !sprites_.empty() && !capturing_ && !wire_only) {
        recordSpritePass(cmd, frame_index);
        markPass(cmd, frame_index, "Sprites 2D");
    }
    const bool particles_drawn = !particles_.empty() && !capturing_ && !wire_only && (debug_skip_ & 128u) == 0;
    // v3-transparentes: con render.Oit las particulas y los VFX van por el OIT
    // (recordOitTransparents), tambien con el orden comun.
    const bool oit_transparents = (particles_drawn || vfx_pass_.active()) && !capturing_ && !wire_only &&
                                  (debug_skip_ & 128u) == 0 && oitUsable(scene_color_.extent());
    if (particles_drawn && !sorted_transparents && !oit_transparents) {
        recordParticlePass(cmd, frame_index);
        markPass(cmd, frame_index, "Particulas");
    }
    const bool vfx_drawn = vfx_pass_.active() && !capturing_ && !wire_only && (debug_skip_ & 128u) == 0;
    if (vfx_drawn && !sorted_transparents && !oit_transparents) {
        recordVfxPass(cmd, frame_index);
        markPass(cmd, frame_index, "VFX Graph");
    }
    if (sorted_transparents) {
        recordSortedTransparents(cmd, frame_index, (debug_skip_ & 64u) == 0, !sprites_.empty(),
                                 particles_drawn && !oit_transparents, vfx_drawn && !oit_transparents);
        markPass(cmd, frame_index, "Transparentes (orden comun)");
    }
    if (oit_transparents) {
        recordOitTransparents(cmd, frame_index, particles_drawn, vfx_drawn);
        markPass(cmd, frame_index, "Transparentes (OIT)");
    }
    weapon_trails_drawn_ = !weapon_trails_.empty() && weapon_trail_pass_.isValid() && !capturing_ && !wire_only;
    if (weapon_trails_drawn_) {
        recordWeaponTrailPass(cmd, frame_index);
        markPass(cmd, frame_index, "Estelas de armas");
    }
    // Buffer de distorsion (lo lee la composicion): las particulas y los VFX
    // con mezcla Distorsion (tras su simulacion). Sin ninguno solo se graba
    // una vez para dejarlo borrado.
    if (!capturing_) recordDistortionPass(cmd, frame_index, particles_drawn, vfx_drawn);
    // (Si el fuego se simula, los incendios van con el: FireVolumes.)
    if (fire_pass_.active() && !fireSimulated() && !capturing_ && !wire_only) {
        recordFirePass(cmd, frame_index);
        markPass(cmd, frame_index, "Fuego y humo");
    }
    if (precipitation_.drawsSomething() && !capturing_ && !wire_only) {
        recordPrecipitationPass(cmd, frame_index);
        markPass(cmd, frame_index, "Lluvia y nieve");
    }
    if (drawModeNow() == SceneDrawMode::LitWireframe && *skinned_pass_.wireOverlayPipeline()) {
        recordWireOverlayPass(cmd, frame_index);
        markPass(cmd, frame_index, "Lineas (Wireframe)");
    }
    recordFilterHistoryCopies(cmd);
    markPass(cmd, frame_index, "Copias de historia");
    early_post_active_ = !psx() && earlyPostChain();
    if (psx() && !capturing_) {
        recordPsxPost(cmd, frame_index);
    } else if (early_post_active_) {
        recordEarlyPostChain(cmd, frame_index);
    } else {
    if (upscaling_) {
        recordUpscalePass(cmd);
        markPass(cmd, frame_index, activeUpscaler() == Upscaler::Fsr1   ? "FSR 1"
                                   : activeUpscaler() == Upscaler::Fsr3 ? "FSR 3"
                                   : activeUpscaler() == Upscaler::Dlss ? "DLSS"
                                                                        : "TAA / escalado");
    }
    recordCameraFxPass(cmd);
    markPass(cmd, frame_index, "Motion blur + profundidad de campo");
    recordBloomPass(cmd);
    markPass(cmd, frame_index, "Bloom");
    recordLightShaftPass(cmd);
    markPass(cmd, frame_index, "Rayos de luz");
    // La exposicion es de la vista principal. En VR miden los dos ojos: el
    // segundo solo suma su histograma, que el primero promedia (con el suyo)
    // en el frame siguiente; asi los dos ojos usan la misma exposicion y una
    // luz que solo ve un ojo no la hace saltar.
    // Apagada, la composicion usa la exposicion manual (settings.exposure.z =
    // 0): sin histograma ni promedio. Al volver a encenderla, sin transicion
    // desde el valor viejo.
    if (!post_.auto_exposure) {
        exposure_reset_pending_ = true;
    } else if (!secondary_view_) {
        recordAutoExposurePass(cmd);
    }
    markPass(cmd, frame_index, "Auto-exposicion");
    recordCompositePass(cmd, frame_index);
    markPass(cmd, frame_index, "Composicion");
    }
    // Salida HDR: copia de la escena compuesta (mascara de lo que se dibuja
    // encima; un pase nuevo de aqui al FXAA va tambien en su lista).
    recordHdrSceneSnapshot(cmd);
    // Planos de camara del video (lejano: donde no hay geometria; cercano:
    // encima). Solo en la vista de juego, antes de la UI en el mundo.
    if (video_planes_enabled_ && video_textures_.hasPlanes() && !editor_helpers_ && !capturing_ &&
        render_texture_target_ < 0 && xr_eye_target_ < 0 && !xr_view_frame_ &&
        drawModeNow() != SceneDrawMode::Wireframe) {
        recordVideoPlanes(cmd, frame_index);
        markPass(cmd, frame_index, "Video (planos de camara)");
    }
    if (!world_ui_pass_.empty() && !capturing_ && drawModeNow() != SceneDrawMode::Wireframe) {
        recordWorldUiPass(cmd, frame_index);
        markPass(cmd, frame_index, "UI en el mundo");
    }
    if (!game_outlines_.empty() && !capturing_ && drawModeNow() != SceneDrawMode::Wireframe) {
        recordGameOutlinePass(cmd, frame_index);
        markPass(cmd, frame_index, "Contornos de juego");
    }
    if (!outlined_actors_.empty() && editor_helpers_) {
        recordOutlinePass(cmd, frame_index);
        markPass(cmd, frame_index, "Contorno de seleccion");
    }
    if (pick_requested_ && !capturing_ && editor_helpers_) {
        recordPickPass(cmd, frame_index);
        markPass(cmd, frame_index, "Picking");
    }
    if (!capturing_ && ((!overlay_geometry_.empty() && editor_helpers_) ||
                        (!debug_geometry_.empty() && render_texture_target_ < 0))) {
        recordOverlayPass(cmd, frame_index);
        markPass(cmd, frame_index, "Gizmos 3D");
    }
    if (xr_eye_target_ >= 0) recordXrEyeCopy(cmd);
    else if (render_texture_target_ >= 0) recordRenderTextureCopy(cmd);
    else if (view_images_used_) recordViewCopy(cmd);
    if (presenting_) recordPostProcessPass(cmd, image_index);
    markPass(cmd, frame_index, "FXAA + presentacion");

    cmd.end();
}

void VulkanRenderer::recordShadowPass(const vk::raii::CommandBuffer& cmd,
                                      std::uint32_t frame_index) {
    // (Capturas de sondas: sus formas de mezcla, si no se grabaron ya.)
    recordMorph(cmd, frame_index);
    prepareFarShadowLayer(cmd);
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    const vk::Extent2D extent = shadow_map_.extent();
    const vk::ImageSubresourceRange all_cascades{vk::ImageAspectFlagBits::eDepth, 0, 1, 0,
                                                 scene::kShadowCascadeCount};
    const bool cached = shadow_map_.hasStaticCache();

    bool all_due = true;
    bool any_due = false;
    bool any_update = false;
    for (std::uint32_t i = 0; i < scene::kShadowCascadeCount; ++i) {
        all_due = all_due && cascade_due_[i];
        any_due = any_due || cascade_due_[i];
        any_update = any_update || cascade_due_[i] || cascade_animated_[i] || cascade_had_animated_[i];
    }
    const auto barrier = [&](vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                             vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                             vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
        vk::ImageMemoryBarrier2 b{};
        b.srcStageMask = src_stage;
        b.srcAccessMask = src_access;
        b.dstStageMask = dst_stage;
        b.dstAccessMask = dst_access;
        b.oldLayout = from;
        b.newLayout = to;
        b.image = image;
        b.subresourceRange = all_cascades;
        vk::DependencyInfo dependency{};
        dependency.setImageMemoryBarriers(b);
        compat::pipelineBarrier(cmd, dependency);
    };
    const vk::PipelineStageFlags2 depth_stages = Stage::eEarlyFragmentTests | Stage::eLateFragmentTests;
    const vk::AccessFlags2 depth_access =
        Access::eDepthStencilAttachmentWrite | Access::eDepthStencilAttachmentRead;
    const vk::Image map = *shadow_map_.image().handle();

    // Una cascada en `view`: borrada y con lo que diga `which`, o (sin borrar)
    // solo los animados encima de lo que ya hay.
    static const bool cascade_marks = std::getenv("CRAMION_SHADOW_MARKS") != nullptr;
    const auto draw_cascade = [&](const vk::raii::ImageView& view, std::uint32_t cascade, ShadowActors which) {
        static constexpr std::array<const char*, 4> kStill = {"Cascada 0", "Cascada 1", "Cascada 2", "Cascada 3"};
        static constexpr std::array<const char*, 4> kMoving = {"Cascada 0: lo que se mueve", "Cascada 1: lo que se mueve",
                                                               "Cascada 2: lo que se mueve", "Cascada 3: lo que se mueve"};
        const char* const name = (which == ShadowActors::Animated ? kMoving : kStill)[cascade & 3u];
        const bool counted = cascade_marks && gpu_detail_;
        if (counted) gpu_profiler_.countBegin(cmd, frame_index, name);
        vk::RenderingAttachmentInfo depth_attachment{};
        depth_attachment.imageView = *view;
        depth_attachment.imageLayout = compat::depthAttachmentLayout();
        depth_attachment.loadOp =
            which == ShadowActors::Animated ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eClear;
        depth_attachment.storeOp = vk::AttachmentStoreOp::eStore;
        depth_attachment.clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}};

        vk::RenderingInfo rendering_info{};
        rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
        rendering_info.layerCount = 1;
        rendering_info.pDepthAttachment = &depth_attachment;

        // Con las sombras apagadas (o sin quien lea las cascadas: sol
        // horneado) basta con dejar el mapa limpio: todo queda a profundidad
        // maxima, o sea, sin nada que ocluya.
        if (!sun_cascades_needed_) {
            compat::beginRendering(cmd, rendering_info);
        } else {
            const core::Mat4& light_view_projection = rendered_cascades_[cascade].light_view_projection;
            const bool marks = device_.checkpointsEnabled();  // (diagnostico de cuelgues)
            static const char kActorsMark[] = "Sombras: actores";
            static const char kTerrainMark[] = "Sombras: terreno";
            static const char kVoxelMark[] = "Sombras: voxeles";
            static const char kFoliageMark[] = "Sombras: vegetacion";
            if (marks) cmd.setCheckpointNV(*kActorsMark);
            beginSunMap(cmd, frame_index, rendering_info,
                        vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f},
                        vk::Rect2D{vk::Offset2D{0, 0}, extent}, static_cast<int>(cascade), light_view_projection,
                        rendered_cascades_[cascade].texel_world_size, which);
            if (which != ShadowActors::Animated) {
                const scene::SunShadowVolume volume = cascadeVolume(cascade);
                // Con los trozos de este frame (prepare() ya paso): la firma
                // con que queda dibujada (updateUniforms la compara). Una
                // vista aislada redibuja todo y luego invalida: no cuenta.
                if (!isolated() && render_texture_target_ < 0) {
                    terrain_shadow_signature_[cascade & 3u] = cascadeTerrainSignature(cascade);
                }
                if (marks) cmd.setCheckpointNV(*kTerrainMark);
                // Los trozos cuya sombra toca lo que se ve, como los modelos y los
                // arboles (con su margen de giro y de paso).
                std::function<bool(const core::Aabb&)> in_slice;
                if (shadow_slices_valid_ && cascade < scene::kShadowCascadeCount) {
                    in_slice = [this, cascade](const core::Aabb& box) {
                        return shadow_slice_frustums_[cascade].intersectsSwept(
                            box, shadow_light_travel_ * shadowSweep(cascade, box.max.y), shadow_slice_pad_[cascade]);
                    };
                }
                terrain_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], light_view_projection, false,
                                           sun_shadow_layers_, &volume, in_slice);  // (capas, RM2-capas)
                if (marks) cmd.setCheckpointNV(*kVoxelMark);
                // Sin las cuevas cerradas (el sol no llega; la corteza ya tapa).
                // Los que proyectan se eligen SOLO por la luz (la columna de
                // la cascada hacia el sol, sin plano cercano: depth clamp),
                // nunca por lo que ve la camara. Antes, ademas, solo las
                // secciones cuya sombra barrida tocaba el trozo de vista de la
                // cascada: con la cascada guardada de otro encuadre, una sombra
                // cuyo arbol o pared quedaba fuera de la vista desaparecia al
                // dejar de mirarlo, y lo que estaba muy por encima (islas
                // flotantes a 140-240 m) no entraba en las cascadas cercanas:
                // debajo no habia sombra y solo la ponia la ultima cascada (la
                // grande, de borde duro). CRAMION_VOXEL_SHADOW_SLICE=1 vuelve
                // al recorte por la vista (comparar).
                std::function<bool(const core::Aabb&)> keep;
                static const bool slice_cull = std::getenv("CRAMION_VOXEL_SHADOW_SLICE") != nullptr;
                if (slice_cull && shadow_slices_valid_ && cascade < scene::kShadowCascadeCount) {
                    const core::Frustum& slice = shadow_slice_frustums_[cascade];
                    const float rise = std::max(-shadow_light_travel_.y, 0.04f);
                    const Vec3 travel = shadow_light_travel_ * (shadow_slice_reach_[cascade] / std::min(rise, 1.0f));
                    const float pad = shadow_slice_pad_[cascade];
                    keep = [&slice, travel, pad](const core::Aabb& box) {
                        const Vec3 center = (box.min + box.max) * 0.5f;
                        const float radius = core::length(box.max - box.min) * 0.5f;
                        return slice.intersectsSwept(center, center + travel, radius + pad);
                    };
                } else if (cascade < scene::kShadowCascadeCount) {
                    // Hacia el sol, solo lo bastante alto para tapar algo de la
                    // cascada: una seccion a `d` m de su esfera en la direccion
                    // del sol tiene que subir al menos d * seno(elevacion) por
                    // encima de lo mas bajo de la esfera. Con el sol rasante, sin
                    // esto la columna hacia el sol metia todo el terreno cargado
                    // (30 ms de cascadas al atardecer); asi sigue entrando lo que
                    // de verdad tapa (montes, islas flotantes, lo de fuera de la
                    // vista) y no depende de la camara (scene::SunShadowVolume).
                    keep = [volume](const core::Aabb& box) { return volume.reaches(box); };
                }
                // Bloques y vegetacion: si sus capas tienen sombra del sol (RM2-capas).
                if (scene::layersVisible(voxel_layers_, sun_shadow_layers_)) {
                    voxel_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], light_view_projection,
                                             /*sun=*/true, keep);
                }
                if (marks) cmd.setCheckpointNV(*kFoliageMark);
                if (scene::layersVisible(foliage_layers_, sun_shadow_layers_)) {
                    foliage_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], light_view_projection,
                                               static_cast<int>(cascade));
                }
            }
        }
        compat::endRendering(cmd);
        // Diagnostico (CRAMION_SHADOW_MARKS=1): el tiempo de GPU de cada
        // cascada por separado en el perfilador, lo que se mueve aparte.
        if (counted) gpu_profiler_.countEnd(cmd, frame_index);
        if (cascade_marks) markPass(cmd, frame_index, name);
    };

    if (!cached) {
        if (!any_due) return;  // ninguna cambia: el mapa sigue como textura
        // --- Sin cache: las cascadas que tocan, enteras ---
        // El frame anterior las dejo como textura de la pasada de iluminacion.
        // Si alguna no se redibuja, su contenido se conserva (layout
        // anterior); si se redibujan todas, se puede descartar.
        barrier(map, all_due ? vk::ImageLayout::eUndefined : compat::depthReadOnlyLayout(),
                compat::depthAttachmentLayout(), Stage::eFragmentShader | Stage::eComputeShader,
                Access::eShaderSampledRead, depth_stages, depth_access);
        for (std::uint32_t cascade = 0; cascade < scene::kShadowCascadeCount; ++cascade) {
            if (cascade_due_[cascade]) draw_cascade(shadow_map_.cascadeView(cascade), cascade, ShadowActors::All);
        }
        barrier(map, compat::depthAttachmentLayout(), compat::depthReadOnlyLayout(),
                Stage::eLateFragmentTests, Access::eDepthStencilAttachmentWrite, Stage::eFragmentShader,
                Access::eShaderSampledRead);
        return;
    }

    // --- Con cache (como los "cached shadow maps" de Unreal) ---
    // Por cascada:
    //   - se redibuja y tiene animados: lo estatico a la cache, cache -> mapa
    //     y los animados encima;
    //   - se redibuja sin animados: lo estatico directo al mapa, sin cache ni
    //     copia (una capa de 4096 son 64 MB de ida y 64 de vuelta: medio
    //     milisegundo por frame en una GPU media, y mas en una integrada, para
    //     acabar con lo mismo). La capa de la cache queda vieja; si despues
    //     entra un animado, se rellena desde el mapa, que solo tiene lo estatico;
    //   - no se redibuja y tiene (o tenia el frame anterior) animados: cache ->
    //     mapa (borra la silueta de antes) y los animados encima.
    if (!any_update) return;
    const vk::Image cache = *shadow_map_.staticImage().handle();
    std::array<bool, scene::kShadowCascadeCount> into_cache{};
    std::array<bool, scene::kShadowCascadeCount> refill{};
    std::array<bool, scene::kShadowCascadeCount> restore{};
    bool any_into_cache = false;
    bool any_refill = false;
    bool any_restore = false;
    for (std::uint32_t c = 0; c < scene::kShadowCascadeCount; ++c) {
        const bool overlay = !cascade_due_[c] && (cascade_animated_[c] || cascade_had_animated_[c]);
        into_cache[c] = cascade_due_[c] && cascade_animated_[c];
        refill[c] = overlay && cascade_animated_[c] && !shadow_cache_valid_[c];
        restore[c] = into_cache[c] || (overlay && shadow_cache_valid_[c]);
        any_into_cache = any_into_cache || into_cache[c];
        any_refill = any_refill || refill[c];
        any_restore = any_restore || restore[c];
    }
    const auto layer_copies = [&](const std::array<bool, scene::kShadowCascadeCount>& which) {
        std::vector<vk::ImageCopy> copies;
        for (std::uint32_t c = 0; c < scene::kShadowCascadeCount; ++c) {
            if (!which[c]) continue;
            vk::ImageCopy region{};
            region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eDepth, 0, c, 1};
            region.dstSubresource = region.srcSubresource;
            region.extent = vk::Extent3D{extent.width, extent.height, 1};
            copies.push_back(region);
        }
        return copies;
    };
    // Entre frames la cache esta como origen de copia y el mapa como textura.
    // Si se redibujan todas, lo de antes se puede descartar.
    vk::ImageLayout cache_layout = shadow_cache_layout_ready_ && !all_due ? vk::ImageLayout::eTransferSrcOptimal
                                                                          : vk::ImageLayout::eUndefined;
    vk::ImageLayout map_layout = all_due ? vk::ImageLayout::eUndefined : compat::depthReadOnlyLayout();
    const vk::PipelineStageFlags2 readers = Stage::eFragmentShader | Stage::eComputeShader;

    // 1) Lo estatico de las que se redibujan con animados, en la cache.
    if (any_into_cache) {
        barrier(cache, cache_layout, compat::depthAttachmentLayout(), Stage::eTransfer, Access::eTransferRead,
                depth_stages, depth_access);
        for (std::uint32_t c = 0; c < scene::kShadowCascadeCount; ++c) {
            if (into_cache[c]) draw_cascade(shadow_map_.staticCascadeView(c), c, ShadowActors::Static);
        }
        barrier(cache, compat::depthAttachmentLayout(), vk::ImageLayout::eTransferSrcOptimal,
                Stage::eLateFragmentTests, Access::eDepthStencilAttachmentWrite, Stage::eTransfer,
                Access::eTransferRead);
        cache_layout = vk::ImageLayout::eTransferSrcOptimal;
        shadow_cache_layout_ready_ = true;
    }

    // 2) Animados que entran en una cascada cuya cache es vieja: el mapa solo
    //    tiene lo estatico (se dibujo directo y nada encima), pasa a la cache.
    if (any_refill) {
        barrier(map, map_layout, vk::ImageLayout::eTransferSrcOptimal, readers, Access::eShaderSampledRead,
                Stage::eTransfer, Access::eTransferRead);
        barrier(cache, cache_layout, vk::ImageLayout::eTransferDstOptimal, Stage::eTransfer, Access::eTransferRead,
                Stage::eTransfer, Access::eTransferWrite);
        cmd.copyImage(map, vk::ImageLayout::eTransferSrcOptimal, cache, vk::ImageLayout::eTransferDstOptimal,
                      layer_copies(refill));
        barrier(cache, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal, Stage::eTransfer,
                Access::eTransferWrite, Stage::eTransfer, Access::eTransferRead);
        cache_layout = vk::ImageLayout::eTransferSrcOptimal;
        shadow_cache_layout_ready_ = true;
        map_layout = vk::ImageLayout::eTransferSrcOptimal;
    }
    const bool map_was_copied = map_layout == vk::ImageLayout::eTransferSrcOptimal;
    const vk::PipelineStageFlags2 map_src_stage = map_was_copied ? vk::PipelineStageFlags2(Stage::eTransfer) : readers;
    const vk::AccessFlags2 map_src_access =
        map_was_copied ? vk::AccessFlags2(Access::eTransferRead) : vk::AccessFlags2(Access::eShaderSampledRead);

    // 3) Cache -> mapa donde hace falta la base estatica, y el mapa listo
    //    para dibujar.
    if (any_restore) {
        barrier(map, map_layout, vk::ImageLayout::eTransferDstOptimal, map_src_stage, map_src_access, Stage::eTransfer,
                Access::eTransferWrite);
        cmd.copyImage(cache, vk::ImageLayout::eTransferSrcOptimal, map, vk::ImageLayout::eTransferDstOptimal,
                      layer_copies(restore));
        barrier(map, vk::ImageLayout::eTransferDstOptimal, compat::depthAttachmentLayout(), Stage::eTransfer,
                Access::eTransferWrite, depth_stages, depth_access);
        if (cascade_marks) markPass(cmd, frame_index, "Cascadas: copias");
    } else {
        barrier(map, map_layout, compat::depthAttachmentLayout(), map_src_stage, map_src_access, depth_stages,
                depth_access);
    }

    // 4) Lo estatico directo al mapa (las que se redibujan sin animados) y 5)
    //    los animados encima.
    for (std::uint32_t c = 0; c < scene::kShadowCascadeCount; ++c) {
        if (cascade_due_[c] && !into_cache[c]) {
            draw_cascade(shadow_map_.cascadeView(c), c, ShadowActors::Static);
            shadow_cache_valid_[c] = false;
        } else if (into_cache[c] || refill[c]) {
            shadow_cache_valid_[c] = true;
        }
    }
    for (std::uint32_t c = 0; c < scene::kShadowCascadeCount; ++c) {
        if (cascade_animated_[c]) draw_cascade(shadow_map_.cascadeView(c), c, ShadowActors::Animated);
    }
    barrier(map, compat::depthAttachmentLayout(), compat::depthReadOnlyLayout(), Stage::eLateFragmentTests,
            Access::eDepthStencilAttachmentWrite, readers, Access::eShaderSampledRead);
}

void VulkanRenderer::recordLocalShadowPass(const vk::raii::CommandBuffer& cmd,
                                           std::uint32_t frame_index) {
    // --- Capas que hay que (re)dibujar este frame ---
    // Solo las de luces que han cambiado: el resto conserva su mapa.
    struct ShadowJob {
        const vk::raii::ImageView* view = nullptr;
        vk::Image image;
        std::uint32_t layer = 0;
        vk::Extent2D extent;
        core::Mat4 light_view_projection;
        Vec3 light_position;
        float range = 0.0f;
        // Eje de la cara del cubo, para descartar lo que queda detras. Cero en
        // los focos.
        Vec3 face_axis;
        // Texel del mapa por metro de distancia a la luz (LOD de los actores).
        float texel_scale = 0.0f;
        // Capas de render que proyectan su sombra (Light.shadow_layers).
        std::uint32_t layers = scene::kAllRenderLayers;
    };

    const vk::Image spot_image = *local_shadow_maps_.spotImage().handle();
    const vk::Image point_image = *local_shadow_maps_.pointImage().handle();

    // La cache solo vale para lo estatico: si un actor animado esta al alcance
    // de la luz, su mapa se redibuja cada frame (y uno mas cuando se va, para
    // borrar su silueta).
    const bool static_dirty = local_static_dirty_;
    const bool has_terrain = !terrain_pass_.empty();
    // `full`: hay que rehacerla entera (luz o escena cambiadas, terreno con
    // otro LOD); si no, solo la tocan los animados.
    const auto needs_render = [this, static_dirty, has_terrain](bool active, bool dirty, const Vec3& position,
                                                                float range, bool& had_actor,
                                                                std::uint64_t& terrain_signature, bool& full) {
        const bool touches = active && actorsTouch(position, range);
        // El terreno se dibuja en el mapa con el LOD de la camara: si ese
        // LOD cambia cerca de la luz, el mapa cacheado ya no coincide.
        const std::uint64_t signature =
            active && has_terrain ? terrain_pass_.localSignature(position, range) : 0;
        const bool terrain_changed = signature != terrain_signature;
        full = active && (dirty || static_dirty || terrain_changed);
        const bool render = full || (active && (touches || had_actor));
        had_actor = touches;
        if (render || !active) terrain_signature = signature;
        return render;
    };
    // Caras de una luz puntual (bits 0..5) que tocan los animados (sus esferas
    // de este frame y del anterior): la piramide de 90 grados de cada cara son
    // cuatro planos (eje de la cara +- cada eje perpendicular). Con una
    // antorcha y el jugador cerca solo se redibujan una o dos caras, no seis.
    const auto touched_faces = [this](const Vec3& light, float range) {
        constexpr float kInvSqrt2 = 0.70710678f;
        std::uint8_t mask = 0;
        for (const core::Vec4& sphere : moved_spheres_) {
            const Vec3 c = Vec3{sphere.x, sphere.y, sphere.z} - light;
            const float reach = range + sphere.w;
            if (core::dot(c, c) > reach * reach) continue;
            for (std::uint32_t face = 0; face < scene::kPointShadowFaceCount; ++face) {
                const Vec3 d = scene::LocalLightShadows::faceDirection(face);
                const float along = core::dot(c, d);
                bool inside = true;
                for (const Vec3& e : {Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f}, Vec3{0.0f, 0.0f, 1.0f}}) {
                    if (std::abs(core::dot(e, d)) > 0.5f) continue;
                    const float across = core::dot(c, e);
                    if ((along - across) * kInvSqrt2 < -sphere.w || (along + across) * kInvSqrt2 < -sphere.w) {
                        inside = false;
                        break;
                    }
                }
                if (inside) mask = static_cast<std::uint8_t>(mask | (1u << face));
            }
        }
        return mask;
    };

    std::vector<ShadowJob> jobs;
    // Solo con la escena de verdad: un render aislado (miniaturas del
    // Proyecto, capturas) tiene otros actores (el modelo de la miniatura) y
    // dejaba sus siluetas en la cache de una luz: sombras sin objeto (discos,
    // cuadrados) que no se volvian a dibujar.
    // (PSX: sus luces locales van por vertice, sin mapas. Lo que cambie
    // entretanto queda apuntado, como con las sombras apagadas.)
    if (shadowsOn() && !isolated() && !psx()) {  // UNLIT: shadowsOn
        local_static_dirty_ = false;
        for (std::uint32_t slot = 0; slot < scene::kMaxShadowedSpotLights; ++slot) {
            const scene::SpotShadow& spot = local_shadows_.spots()[slot];
            bool full = false;
            if (!needs_render(spot.active, spot.dirty, spot.position, spot.range,
                              spot_had_actor_[slot], spot_terrain_signature_[slot], full)) {
                continue;
            }
            jobs.push_back(ShadowJob{&local_shadow_maps_.spotView(slot), spot_image, slot,
                                     local_shadow_maps_.spotExtent(), spot.light_view_projection,
                                     spot.position, spot.range, Vec3{}, spot.texel_scale, spot.layers});
        }

        for (std::uint32_t slot = 0; slot < scene::kMaxShadowedPointLights; ++slot) {
            const scene::PointShadow& point = local_shadows_.points()[slot];
            bool full = false;
            const std::uint8_t had_faces = point_had_faces_[slot];
            if (!needs_render(point.active(), point.dirty, point.position, point.range,
                              point_had_actor_[slot], point_terrain_signature_[slot], full)) {
                point_had_faces_[slot] = 0;
                continue;
            }
            // Las que tocan ahora, y una vez mas las que tocaban (borrar la
            // silueta de antes); enteras si cambio la luz o lo estatico.
            const std::uint8_t now_faces = touched_faces(point.position, point.range);
            point_had_faces_[slot] = now_faces;
            const std::uint8_t faces = full ? std::uint8_t{0x3F} : static_cast<std::uint8_t>(now_faces | had_faces);
            for (std::uint32_t face = 0; face < scene::kPointShadowFaceCount; ++face) {
                if ((faces & (1u << face)) == 0) continue;
                jobs.push_back(ShadowJob{&local_shadow_maps_.pointFaceView(slot, face), point_image,
                                         slot * scene::kPointShadowFaceCount + face,
                                         local_shadow_maps_.pointExtent(),
                                         point.face_view_projection[face], point.position,
                                         point.range,
                                         scene::LocalLightShadows::faceDirection(face),
                                         point.texel_scale, point.layers});
            }
        }
    }

    // --- Barreras de entrada y salida ---
    // El primer frame todas las capas salen de un layout indefinido; despues
    // viven en solo lectura y solo se tocan las que se redibujan.
    std::vector<vk::ImageMemoryBarrier2> to_attachment;
    std::vector<vk::ImageMemoryBarrier2> to_read;

    if (!local_shadow_layout_ready_) {
        const std::array<std::pair<vk::Image, std::uint32_t>, 2> all_layers = {
            std::pair{spot_image, LocalShadowMaps::kSpotLayerCount},
            std::pair{point_image, LocalShadowMaps::kPointLayerCount}};

        for (const auto& [image, count] : all_layers) {
            to_attachment.push_back(depthLayersBarrier(image, 0, count, vk::ImageLayout::eUndefined,
                                                       compat::depthAttachmentLayout()));
            to_read.push_back(depthLayersBarrier(image, 0, count,
                                                 compat::depthAttachmentLayout(),
                                                 compat::depthReadOnlyLayout()));
        }
    } else {
        for (const ShadowJob& job : jobs) {
            to_attachment.push_back(depthLayersBarrier(job.image, job.layer, 1,
                                                       compat::depthReadOnlyLayout(),
                                                       compat::depthAttachmentLayout()));
            to_read.push_back(depthLayersBarrier(job.image, job.layer, 1,
                                                 compat::depthAttachmentLayout(),
                                                 compat::depthReadOnlyLayout()));
        }
    }

    if (to_attachment.empty()) {
        return;  // Todo sigue en cache.
    }

    vk::DependencyInfo to_attachment_dependency{};
    to_attachment_dependency.setImageMemoryBarriers(to_attachment);
    compat::pipelineBarrier(cmd, to_attachment_dependency);

    // --- Una pasada por capa ---
    for (const ShadowJob& job : jobs) {
        vk::RenderingAttachmentInfo depth_attachment{};
        depth_attachment.imageView = **job.view;
        depth_attachment.imageLayout = compat::depthAttachmentLayout();
        depth_attachment.loadOp = vk::AttachmentLoadOp::eClear;
        depth_attachment.storeOp = vk::AttachmentStoreOp::eStore;
        depth_attachment.clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}};

        vk::RenderingInfo rendering_info{};
        rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, job.extent};
        rendering_info.layerCount = 1;
        rendering_info.pDepthAttachment = &depth_attachment;

        compat::beginRendering(cmd, rendering_info);

        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(job.extent.width),
                                        static_cast<float>(job.extent.height), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, job.extent});

        recordActorShadows(cmd, frame_index, job.light_view_projection, job.light_position,
                           job.range, job.texel_scale, ShadowActors::All, job.layers);
        // El terreno y los bloques tambien tapan la luz de antorchas y focos.
        terrain_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], job.light_view_projection,
                                   /*local=*/true, job.layers);
        if (scene::layersVisible(voxel_layers_, job.layers)) {
            voxel_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], job.light_view_projection);
        }

        compat::endRendering(cmd);
    }

    vk::DependencyInfo to_read_dependency{};
    to_read_dependency.setImageMemoryBarriers(to_read);
    compat::pipelineBarrier(cmd, to_read_dependency);

    local_shadow_layout_ready_ = true;
}

void VulkanRenderer::recordGeometryPass(const vk::raii::CommandBuffer& cmd,
                                        std::uint32_t frame_index) {
    wire_gbuffer_ = drawModeNow() == SceneDrawMode::Wireframe && device_.fillModeNonSolidSupported();
    terrain_pass_.setWireframe(wire_gbuffer_);
    voxel_pass_.setWireframe(wire_gbuffer_);
    foliage_pass_.setWireframe(wire_gbuffer_);
    const vk::Extent2D extent = gbuffer_.extent();
    const auto attachments = gbuffer_.colorAttachments();

    // Oclusion en dos fases solo para la camara de pantalla: las caras de la
    // sonda (y el culling de oclusion apagado) dibujan todo lo que esta en el
    // campo de vision, sin tocar la visibilidad guardada.
    const bool occlusion = occlusion_culling_enabled_ && !isolated();

    // --- Culling en GPU, fase temprana: lo visible el frame anterior ---
    // (No en el modo compatible: el escenario lo dibuja drawCpuActors.)
    const bool gpu_scenery = !device_.compatMode() && gpu_culling_.clusterCount() > 0 && !layer_override_;
    // El vidrio solo se prueba contra la piramide si se construye este frame
    // (abajo); si no, la de un frame o una vista anterior no vale.
    glass_occlusion_ready_ = false;
    if (gpu_scenery) gpu_culling_.recordCull(cmd, frame_index, 0, occlusion);
    // Geometria virtualizada: lo mismo, con sus propias listas (VirtualGeometry.h).
    const bool virtual_scenery = (debug_skip_ & 8u) == 0 && prepareVirtualView(frame_index, occlusion);
    if (virtual_scenery) virtual_geometry_.recordEarly(cmd, frame_index);
    // GPU-CUELGUE: marcas finas dentro de la geometria (solo checkpoints NVIDIA, sin medir):
    // los cuelgues de 1.0.3x quedaban "despues de Nubes" sin saber en que parte.
    markDetail(cmd, frame_index, "Geometria: culling 0");

    // --- Los tres destinos pasan a destino de color ---
    std::array<vk::ImageMemoryBarrier2, GBuffer::kColorAttachmentCount + 1> barriers{};
    for (std::size_t i = 0; i < attachments.size(); ++i) {
        barriers[i] = colorBarrier(
            *attachments[i]->handle(), vk::ImageLayout::eUndefined,
            vk::ImageLayout::eColorAttachmentOptimal,
            vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderSampledRead,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite);
    }

    // --- Y la profundidad a destino de profundidad ---
    // El frame anterior la dejo como textura de la pasada de iluminacion.
    vk::ImageMemoryBarrier2& depth_barrier = barriers[GBuffer::kColorAttachmentCount];
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader |
                                 vk::PipelineStageFlagBits2::eComputeShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                                  vk::AccessFlagBits2::eShaderSampledRead;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                                  vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = vk::ImageLayout::eUndefined;
    depth_barrier.newLayout = compat::depthAttachmentLayout();
    depth_barrier.image = *gbuffer_.depth().handle();
    depth_barrier.subresourceRange =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};

    vk::DependencyInfo dependency{};
    dependency.setImageMemoryBarriers(barriers);
    compat::pipelineBarrier(cmd, dependency);

    // El pase de geometria: limpiando (fase temprana) o conservando lo ya
    // dibujado (fase tardia).
    std::array<vk::RenderingAttachmentInfo, GBuffer::kColorAttachmentCount> color_attachments{};
    vk::RenderingAttachmentInfo depth_attachment{};
    const auto opening = [&](bool clear, vk::RenderingFlags flags) {
        for (std::size_t i = 0; i < attachments.size(); ++i) {
            color_attachments[i].imageView = *attachments[i]->view();
            color_attachments[i].imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
            color_attachments[i].loadOp =
                clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad;
            color_attachments[i].storeOp = vk::AttachmentStoreOp::eStore;
            // Alfa 0 en el destino de posiciones = "aqui no hay geometria", que es
            // lo que la pasada de iluminacion interpreta como cielo.
            color_attachments[i].clearValue =
                vk::ClearValue{vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f}};
        }

        depth_attachment.imageView = *gbuffer_.depth().view();
        depth_attachment.imageLayout = compat::depthAttachmentLayout();
        depth_attachment.loadOp = clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad;
        depth_attachment.storeOp = vk::AttachmentStoreOp::eStore;
        depth_attachment.clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}};

        vk::RenderingInfo rendering_info{};
        rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
        rendering_info.layerCount = 1;
        rendering_info.setColorAttachments(color_attachments);
        // Modo compatible: 4 destinos (sin el modelo de sombreado).
        rendering_info.colorAttachmentCount = GBuffer::activeColorAttachments();
        rendering_info.pDepthAttachment = &depth_attachment;
        rendering_info.flags = flags;
        return rendering_info;
    };
    const auto set_area = [&](const vk::raii::CommandBuffer& out) {
        out.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                        static_cast<float>(extent.height), 0.0f, 1.0f});
        out.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    };
    const auto begin_rendering = [&](bool clear, vk::RenderingFlags flags = {}) {
        compat::beginRendering(cmd, opening(clear, flags));
        set_area(cmd);
    };
    // v42: los lotes de una fase, entre varios hilos si son muchos (`pieces` > 1).
    // Van en su propio trozo de la pasada, que se queda en suspenso: antes y
    // despues se sigue dibujando en la misma, sin volver a cargar ni a guardar nada.
    using Part = vk::RenderingFlagBits;
    const auto draw_batches = [&](std::uint32_t phase, std::size_t pieces, const vk::RenderingInfo& info) {
        ParallelCommands::Target target;
        const auto formats = gbuffer_.colorFormats();
        std::copy(formats.begin(), formats.end(), target.colors.begin());
        target.color_count = GBuffer::activeColorAttachments();
        target.depth = gbuffer_.depthFormat();
        parallel_commands_.record(cmd, info, target, pieces, [&](const vk::raii::CommandBuffer& out, std::size_t piece) {
            set_area(out);
            recordClusterBatches(out, frame_index, phase, ParallelCommands::firstOf(shown_batches_.size(), pieces, piece),
                                 ParallelCommands::firstOf(shown_batches_.size(), pieces, piece + 1));
        });
    };
    constexpr std::size_t kBatchGrain = 96;  // lotes por tramo, como poco
    const auto pieces_of = [&](std::uint32_t phase) -> std::size_t {
        if (!prepareClusterDraws(frame_index, phase)) return 0;
        return psx() ? 1 : parallel_commands_.pieces(shown_batches_.size(), kBatchGrain);
    };

    // --- Fase temprana: animados + lo que era visible ---
    const std::size_t early_pieces = gpu_scenery && (debug_skip_ & 8u) == 0 ? pieces_of(0) : 0;
    begin_rendering(/*clear=*/true, early_pieces > 1 ? vk::RenderingFlags(Part::eSuspending) : vk::RenderingFlags{});
    // El arma en primera persona, la primera: tapa lo de detras (RM-capas).
    if ((debug_skip_ & 2u) == 0) drawViewmodelActors(cmd, frame_index, extent);
    if (gpu_detail_) gpu_profiler_.countBegin(cmd, frame_index, "Geometria: animados");
    if ((debug_skip_ & 2u) == 0) drawCpuActors(cmd, frame_index);
    if (gpu_detail_) gpu_profiler_.countEnd(cmd, frame_index);
    markDetail(cmd, frame_index, "Geometria: animados");
    // El escenario visible el frame anterior antes que el terreno: en una
    // ciudad el suelo de las calles y las plazas tapa el terreno de debajo, y
    // con el terreno primero se sombreaba entero (su shader es de los mas
    // caros: alturas, pesos y hasta 8 capas) para que luego lo pisara todo.
    // Asi la prueba de profundidad lo descarta antes del shader. La
    // profundidad final es la misma y todo sigue entrando en la Hi-Z.
    if (early_pieces > 1) {
        compat::endRendering(cmd);
        draw_batches(0, early_pieces, opening(/*clear=*/true, Part::eResuming | Part::eSuspending));
        begin_rendering(/*clear=*/true, Part::eResuming);
    } else if (early_pieces == 1) {
        if (gpu_detail_) gpu_profiler_.countBegin(cmd, frame_index, "Geometria: clusters");
        recordClusterBatches(cmd, frame_index, 0, 0, shown_batches_.size());
        if (gpu_detail_) gpu_profiler_.countEnd(cmd, frame_index);
    }
    if (virtual_scenery) drawVirtualGeometry(cmd, frame_index, 0);
    markDetail(cmd, frame_index, "Geometria: clusters");
    // El terreno, pronto: tapa mucho y entra en la piramide Hi-Z.
    // (Cada terreno, con su hierba, si la culling mask de esta vista ve sus capas: RM2-capas.)
    terrain_pass_.setViewLayers(view_layers_);
    // La hierba, antes que el terreno: lo que tapan las briznas no pasa por el
    // shader del suelo. No entra en las caras de la sonda: sus briznas estan
    // recortadas para la camara de pantalla y en un cubo de 128 no se notan.
    if (!capturing_ && (debug_skip_ & 16u) == 0) terrain_pass_.recordGrassGBuffer(cmd, frame_index, skin_sets_[frame_index]);
    if ((debug_skip_ & 16u) == 0) terrain_pass_.recordGBuffer(cmd, frame_index, skin_sets_[frame_index]);
    markDetail(cmd, frame_index, "Geometria: terreno y hierba");
    // Los voxeles tambien tapan mucho: pronto, de cerca a lejos.
    if ((debug_skip_ & 1u) == 0 && scene::layersVisible(voxel_layers_, view_layers_)) {
        voxel_pass_.recordGBuffer(cmd, frame_index, skin_sets_[frame_index]);
    }
    markDetail(cmd, frame_index, "Geometria: voxeles");
    // Vegetacion: una llamada indirecta por especie (sus 3 niveles).
    if ((debug_skip_ & 32u) == 0 && scene::layersVisible(foliage_layers_, view_layers_)) {
        foliage_pass_.recordGBuffer(cmd, frame_index, skin_sets_[frame_index]);
    }
    markDetail(cmd, frame_index, "Geometria: vegetacion");
    compat::endRendering(cmd);

    if (!occlusion || (!gpu_scenery && !virtual_scenery)) {
        if (virtual_scenery) virtual_geometry_.recordStats(cmd, frame_index);
        return;
    }
    if (virtual_scenery) virtual_geometry_.recordDrawToLate(cmd);

    // --- Piramide Hi-Z con la profundidad de lo ya dibujado ---
    vk::ImageMemoryBarrier2 depth_to_read{};
    depth_to_read.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_to_read.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_to_read.dstStageMask = vk::PipelineStageFlagBits2::eComputeShader;
    depth_to_read.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    depth_to_read.oldLayout = compat::depthAttachmentLayout();
    depth_to_read.newLayout = compat::depthReadOnlyLayout();
    depth_to_read.image = *gbuffer_.depth().handle();
    depth_to_read.subresourceRange = depth_barrier.subresourceRange;
    pipelineBarrier(cmd, depth_to_read);

    gpu_culling_.recordHiZ(cmd, virtual_scenery);
    hiz_view_projection_ = current_jittered_view_projection_;
    hiz_ready_ = true;
    markDetail(cmd, frame_index, "Geometria: Hi-Z");
    // El vidrio de esta vista se prueba contra esta piramide (recien hecha
    // con esta camara; solo en la vista principal: las sondas, las Render
    // Textures y los ojos de VR tienen otra). CRAMION_GLASS_OCCLUSION=0 lo
    // apaga (para comparar).
    static const bool glass_occlusion = [] {
        const char* value = std::getenv("CRAMION_GLASS_OCCLUSION");
        return value == nullptr || std::strcmp(value, "0") != 0;
    }();
    glass_occlusion_ready_ =
        glass_occlusion && !capturing_ && render_texture_target_ < 0 && xr_eye_target_ < 0;

    // --- Fase tardia: lo recien descubierto, probado contra la Hi-Z ---
    if (gpu_scenery) gpu_culling_.recordCull(cmd, frame_index, 1, true);
    if (virtual_scenery) virtual_geometry_.recordLate(cmd, frame_index);
    markDetail(cmd, frame_index, "Geometria: culling 1");

    vk::ImageMemoryBarrier2 depth_to_attachment = depth_to_read;
    depth_to_attachment.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader;
    depth_to_attachment.srcAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    depth_to_attachment.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                       vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_to_attachment.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                        vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_to_attachment.oldLayout = compat::depthReadOnlyLayout();
    depth_to_attachment.newLayout = compat::depthAttachmentLayout();
    pipelineBarrier(cmd, depth_to_attachment);

    // Los destinos de color siguen en su layout: basta con ordenar las
    // escrituras de las dos fases.
    vk::MemoryBarrier2 color_order{};
    color_order.srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    color_order.srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite;
    color_order.dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
    color_order.dstAccessMask =
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
    vk::DependencyInfo color_dependency{};
    color_dependency.setMemoryBarriers(color_order);
    compat::pipelineBarrier(cmd, color_dependency);

    const std::size_t late_pieces = gpu_scenery ? pieces_of(1) : 0;
    if (late_pieces > 1) {
        draw_batches(1, late_pieces, opening(/*clear=*/false, virtual_scenery ? vk::RenderingFlags(Part::eSuspending)
                                                                              : vk::RenderingFlags{}));
        if (virtual_scenery) begin_rendering(/*clear=*/false, Part::eResuming);
    } else {
        begin_rendering(/*clear=*/false);
        if (gpu_detail_) gpu_profiler_.countBegin(cmd, frame_index, "Geometria: clusters, fase 1");
        if (late_pieces == 1) recordClusterBatches(cmd, frame_index, 1, 0, shown_batches_.size());
        if (gpu_detail_) gpu_profiler_.countEnd(cmd, frame_index);
    }
    if (virtual_scenery) drawVirtualGeometry(cmd, frame_index, 1);
    if (late_pieces <= 1 || virtual_scenery) compat::endRendering(cmd);
    if (virtual_scenery) virtual_geometry_.recordStats(cmd, frame_index);
    markDetail(cmd, frame_index, "Geometria: clusters, fase 1");
}

// Arma en primera persona (viewmodel, RM-capas). Sus actores ya traen el
// transform del campo de vision del viewmodel (updateActors); aqui se dibujan
// los primeros, con el viewport comprimido a [0, viewmodel_depth_range_] de la
// profundidad: quedan delante de todo el mundo (no atraviesan paredes) y lo
// que tapan ni se sombrea. Van al G-buffer como los demas: se iluminan, reciben
// sombras (en su posicion junto a la camara) y llevan vectores de movimiento
// (skinned.vert con sus matrices del frame anterior). Lo transparente del arma
// (cristal de la mira) va en recordGlassPass con el mismo viewport comprimido,
// el ultimo: tampoco lo tapan las paredes cercanas.
void VulkanRenderer::drawViewmodelActors(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                         vk::Extent2D extent) {
    if (viewmodel_draws_ == 0 || capturing_ || extent.width == 0 || extent.height == 0) return;
    const core::Frustum frustum(camera_view_projection_);
    bool bound = false;
    bool any = false;
    std::int32_t bound_shader = -1;
    for (const ActorDraw& draw : actor_draws_) {
        if (!draw.viewmodel || draw.shadows_only || draw.smooth_fade || draw.model >= skinned_models_.size()) continue;
        if (!any) {
            cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                            static_cast<float>(extent.height), 0.0f, viewmodel_depth_range_});
            any = true;
        }
        if (!bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *meshGeometryPipeline());
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(), 0,
                                   *skin_sets_[frame_index], nullptr);
            bound = true;
        }
        const SkinnedModel& model = skinned_models_[draw.model];
        bindActorVertices(cmd, frame_index, draw, model);
        cmd.bindIndexBuffer(*model.indices(draw.lod).handle(), 0, vk::IndexType::eUint32);
        const std::vector<asset::SubMesh>& lod_submeshes = model.lodSubmeshes(draw.lod);
        std::uint32_t bound_material = UINT32_MAX;
        const std::uint32_t first_instance = morphFirstInstance(frame_index, draw);
        visible_submeshes_ += forEachVisibleSubmesh(draw, frustum, [&](std::uint32_t i) {
            const asset::SubMesh& submesh = lod_submeshes[i];
            if (submesh.material != bound_material) {
                const SkinnedModel::Material& material = model.materials()[submesh.material];
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(), 1,
                                       *model.materialSet(submesh.material), nullptr);
                GpuSkinnedPush push{};
                push.model = draw.transform;
                push.base_color = material.base_color;
                push.emissive = material.emissive;
                push.material = material.params;
                push.bone_offset = draw.bone_offset;
                push.reflectance = material.reflectance;
                push.flags = (material.shader_flags & (draw.per_submesh ? ~0u : ~GpuSkinnedPush::kFlagLightmap)) |
                             morphMotionFlag(frame_index, draw);
                push.pick_id = material.shading;
                bindMaterialPipeline(cmd, frame_index, material, bound_shader, push, draw.dissolve);
                cmd.pushConstants<GpuSkinnedPush>(*skinned_pass_.geometryLayout(), skinned_pass_.geometryPushStages(),
                                                  0, push);
                bound_material = submesh.material;
            }
            cmd.drawIndexed(submesh.index_count, 1, submesh.first_index, 0, first_instance);
        });
    }
    if (any) {
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                        static_cast<float>(extent.height), 0.0f, 1.0f});
    }
}

void VulkanRenderer::drawCpuActors(const vk::raii::CommandBuffer& cmd,
                                   std::uint32_t frame_index) {
    bool bound = false;
    std::int32_t bound_shader = -1;
    const core::Frustum frustum(camera_view_projection_);

    // Modo compatible: tambien el escenario (sin culling en GPU). Y una captura
    // con otra mascara de capas que la de la camara (RM2-capas, sonda con
    // capas propias): los lotes de la GPU estan hechos con la de la camara,
    // asi que el escenario va por aqui y lo que se ve lo deciden sus capas.
    const bool scenery = device_.compatMode() || layer_override_;
    cpu_rigid_order_.clear();
    for (std::uint32_t d = 0; d < actor_draws_.size(); ++d) {
        if (!scenery && (draw_lites_[d].flags & kLiteRigid) != 0) continue;  // (sin traer su ActorDraw)
        const ActorDraw& draw = actor_draws_[d];
        const bool hidden = layer_override_
                                ? draw.actor_shadows_only || !scene::layersVisible(draw.layers, view_layers_)
                                : draw.shadows_only;
        if ((draw.per_submesh && !scenery) || hidden || draw.smooth_fade || draw.viewmodel) {
            continue;  // Escenario (lo dibuja drawGpuClusters), solo sombras, fundido suave (recordGlassPass)
                       // o arma en primera persona (drawViewmodelActors).
        }
        if (draw.per_submesh) {
            // Rigido del modo compatible: diminuto (como en los lotes de la
            // GPU) fuera; el resto, agrupado abajo.
            if (!draw.tiny) cpu_rigid_order_.push_back(d);
            continue;
        }
        if (!bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *meshGeometryPipeline());
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
                                   *skinned_pass_.geometryLayout(), 0, *skin_sets_[frame_index],
                                   nullptr);
            bound = true;
        }

        const SkinnedModel& model = skinned_models_[draw.model];
        bindActorVertices(cmd, frame_index, draw, model);  // (con formas: los suyos deformados)
        cmd.bindIndexBuffer(*model.indices(draw.lod).handle(), 0, vk::IndexType::eUint32);

        // Solo las submallas dentro del campo de vision. El material (set y
        // push constants) se cambia solo al pasar a otro.
        std::uint32_t bound_material = UINT32_MAX;
        // Batching: submallas seguidas del mismo material en una llamada.
        std::uint32_t run_first = 0;
        std::uint32_t run_count = 0;
        // Formas de mezcla: firstInstance = sus posiciones de antes (skinned.vert).
        const std::uint32_t first_instance = morphFirstInstance(frame_index, draw);
        const auto flush = [&]() {
            if (run_count == 0) return;
            cmd.drawIndexed(run_count, 1, run_first, 0, first_instance);
            run_count = 0;
        };
        // Fundido de LOD de un personaje (ActorDraw::lod_fade): los dos
        // niveles con la pipeline con recorte y tramas complementarias. Leen el
        // mismo registro (el del hueco de sus huesos): el del nivel que sale va
        // despues, con GpuSkinnedPush::kFlagLodFadeOut.
        const bool lod_fading =
            !draw.per_submesh && draw.lod_fade < 1.0f && draw.lod_fade_from <= model.lods().size();
        const bool cut_out = draw.dissolve || lod_fading;
        const auto use_material = [&](std::uint32_t material_index, std::uint32_t extra_flags) {
            flush();
            const SkinnedModel::Material& material = model.materials()[material_index];
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
                                   *skinned_pass_.geometryLayout(), 1,
                                   *model.materialSet(material_index), nullptr);

            GpuSkinnedPush push{};
            push.model = draw.transform;
            push.base_color = material.base_color;
            push.emissive = material.emissive;
            push.material = material.params;
            push.bone_offset = draw.bone_offset;
            push.reflectance = material.reflectance;
            // Con lightmap solo lo rigido de un hueso (per_submesh): el
            // hueco de su instancia es bone_offset + 1 (skinned.vert).
            push.flags = (material.shader_flags & (draw.per_submesh ? ~0u : ~GpuSkinnedPush::kFlagLightmap)) |
                         morphMotionFlag(frame_index, draw) | extra_flags;
            push.pick_id = material.shading;  // modelo de Disney (skinned.frag)
            bindMaterialPipeline(cmd, frame_index, material, bound_shader, push, cut_out);
            cmd.pushConstants<GpuSkinnedPush>(*skinned_pass_.geometryLayout(),
                                              skinned_pass_.geometryPushStages(), 0, push);
            bound_material = material_index;
        };
        const auto add_run = [&](const asset::SubMesh& submesh) {
            if (run_count > 0 && run_first + run_count == submesh.first_index) {
                run_count += submesh.index_count;
            } else {
                flush();
                run_first = submesh.first_index;
                run_count = submesh.index_count;
            }
        };
        // `i` es del LOD elegido (forEachVisibleSubmesh): leer las de LOD0
        // dibujaba otros tramos (o fuera del buffer) en modo compatible.
        const std::vector<asset::SubMesh>& lod_submeshes = model.lodSubmeshes(draw.lod);
        const std::uint32_t drawn = forEachVisibleSubmesh(draw, frustum, [&](std::uint32_t i) {
            const asset::SubMesh& submesh = lod_submeshes[i];
            if (submesh.material != bound_material) use_material(submesh.material, 0u);
            add_run(submesh);
        });
        visible_submeshes_ += drawn;
        flush();
        // El nivel que sale (si se ve: forEachVisibleSubmesh ya probo su esfera).
        if (lod_fading && drawn > 0) {
            bound_material = UINT32_MAX;
            for (const asset::SubMesh& submesh : model.lodSubmeshes(draw.lod_fade_from)) {
                if (model.materials()[submesh.material].transparent) continue;
                if (submesh.material != bound_material) use_material(submesh.material, GpuSkinnedPush::kFlagLodFadeOut);
                add_run(submesh);
                ++visible_submeshes_;
            }
            flush();
        }
    }

    // --- Rigidos del modo compatible, agrupados ---
    // Las piezas de los personajes (cabeza, manos, armadura...) son cientos
    // de actores con pocos modelos: en la GPU de un movil cada dibujo suelto
    // pagaba buffers, set del material, pipeline y push constants. Agrupados
    // por (modelo, LOD, disolucion), cada material se prepara una vez y cada
    // instancia es un drawIndexed con su hueco como firstInstance (el bit 0
    // de flags: skinned.vert lee su matriz de mundo, su registro y su lightmap
    // en ese hueco, como los lotes de la GPU). Mismo culling por submalla.
    if (cpu_rigid_order_.empty()) return;
    std::sort(cpu_rigid_order_.begin(), cpu_rigid_order_.end(), [&](std::uint32_t a, std::uint32_t b) {
        const ActorDraw& x = actor_draws_[a];
        const ActorDraw& y = actor_draws_[b];
        if (x.model != y.model) return x.model < y.model;
        if (x.lod != y.lod) return x.lod < y.lod;
        if (x.dissolve != y.dissolve) return !x.dissolve;
        return a < b;
    });
    if (!bound) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *meshGeometryPipeline());
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(), 0,
                               *skin_sets_[frame_index], nullptr);
        bound_shader = -1;
    }
    std::uint32_t bound_model = UINT32_MAX;
    for (std::size_t start = 0; start < cpu_rigid_order_.size();) {
        const ActorDraw& head = actor_draws_[cpu_rigid_order_[start]];
        std::size_t end = start + 1;
        while (end < cpu_rigid_order_.size()) {
            const ActorDraw& next = actor_draws_[cpu_rigid_order_[end]];
            if (next.model != head.model || next.lod != head.lod || next.dissolve != head.dissolve) break;
            ++end;
        }
        const SkinnedModel& model = skinned_models_[head.model];
        const std::vector<asset::SubMesh>& lod_submeshes = model.lodSubmeshes(head.lod);

        // Submallas visibles de cada instancia (en orden), una sola vez.
        cpu_rigid_visible_.clear();
        cpu_rigid_visible_first_.clear();
        for (std::size_t k = start; k < end; ++k) {
            cpu_rigid_visible_first_.push_back(static_cast<std::uint32_t>(cpu_rigid_visible_.size()));
            visible_submeshes_ += forEachVisibleSubmesh(actor_draws_[cpu_rigid_order_[k]], frustum,
                                                        [&](std::uint32_t i) { cpu_rigid_visible_.push_back(i); });
        }
        cpu_rigid_visible_first_.push_back(static_cast<std::uint32_t>(cpu_rigid_visible_.size()));
        if (cpu_rigid_visible_.empty()) {
            start = end;
            continue;
        }
        if (head.model != bound_model) {
            cmd.bindVertexBuffers(0, *model.vertices().handle(), {0});
            cmd.bindIndexBuffer(*model.indices(head.lod).handle(), 0, vk::IndexType::eUint32);
            bound_model = head.model;
        }

        // Por material (en el orden en que aparece en el modelo): se prepara
        // una vez y se dibujan sus tramos de cada instancia.
        const std::uint32_t material_count = static_cast<std::uint32_t>(model.materials().size());
        cpu_rigid_material_done_.assign(material_count, 0);
        for (std::uint32_t seen = 0; seen < cpu_rigid_visible_.size(); ++seen) {
            const std::uint32_t material_index = lod_submeshes[cpu_rigid_visible_[seen]].material;
            if (material_index >= material_count || cpu_rigid_material_done_[material_index] != 0) continue;
            cpu_rigid_material_done_[material_index] = 1;
            const SkinnedModel::Material& material = model.materials()[material_index];
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(), 1,
                                   *model.materialSet(material_index), nullptr);
            GpuSkinnedPush push{};
            push.model = core::Mat4::identity();
            push.base_color = material.base_color;
            push.emissive = material.emissive;
            push.material = material.params;
            push.reflectance = material.reflectance;
            push.flags = 1u | material.shader_flags;
            push.pick_id = material.shading;  // modelo de Disney (skinned.frag)
            bindMaterialPipeline(cmd, frame_index, material, bound_shader, push, head.dissolve);
            cmd.pushConstants<GpuSkinnedPush>(*skinned_pass_.geometryLayout(), skinned_pass_.geometryPushStages(), 0,
                                              push);
            for (std::size_t k = start; k < end; ++k) {
                const ActorDraw& draw = actor_draws_[cpu_rigid_order_[k]];
                // La matriz de mundo de la instancia va detras de su hueso.
                const std::uint32_t slot = draw.bone_offset + draw.bone_entries - 1;
                const std::size_t local = k - start;
                std::uint32_t run_first = 0;
                std::uint32_t run_count = 0;
                for (std::uint32_t v = cpu_rigid_visible_first_[local]; v < cpu_rigid_visible_first_[local + 1]; ++v) {
                    const asset::SubMesh& submesh = lod_submeshes[cpu_rigid_visible_[v]];
                    if (submesh.material != material_index) continue;
                    if (run_count > 0 && run_first + run_count == submesh.first_index) {
                        run_count += submesh.index_count;
                        continue;
                    }
                    if (run_count > 0) cmd.drawIndexed(run_count, 1, run_first, 0, slot);
                    run_first = submesh.first_index;
                    run_count = submesh.index_count;
                }
                if (run_count > 0) cmd.drawIndexed(run_count, 1, run_first, 0, slot);
            }
        }
        start = end;
    }
}

// G-buffer por mesh shaders: no en Wireframe ni con las lineas encima (esas
// pasadas dibujan los mismos comandos con pipelines de vertices).
bool VulkanRenderer::meshGeometryAllowed() const {
    const SceneDrawMode mode = drawModeNow();
    return !psx() && skinned_pass_.meshShadersEnabled() && mode != SceneDrawMode::Wireframe &&
           mode != SceneDrawMode::LitWireframe;
}

void VulkanRenderer::findShownBatches() {
    static const bool batch_frustum = [] {
        const char* value = std::getenv("CRAMION_BATCH_FRUSTUM");
        return value == nullptr || value[0] != '0';
    }();
    shown_batches_list_ = actor_list_serial_;
    shown_batches_view_ = current_jittered_view_projection_;
    const core::Frustum view(current_jittered_view_projection_);
    const auto shown = [&](const DrawBatch& batch) {
        if (batch.capacity == 0) return false;
        if (!batch_frustum || !batch.bounded) return true;
        constexpr float kMargin = 0.01f;
        const Vec3 margin{kMargin, kMargin, kMargin};
        return view.intersects(core::Aabb{batch.bounds.min - margin, batch.bounds.max + margin});
    };
    constexpr std::size_t kBatches = 1024;  // por tramo
    const std::size_t count = draw_batch_order_.size();
    const std::size_t chunks = (count + kBatches - 1) / kBatches;
    if (shown_batch_chunks_.size() < chunks) shown_batch_chunks_.resize(chunks);
    core::parallelFor(chunks, 1, [&](std::size_t begin, std::size_t end) {
        for (std::size_t c = begin; c < end; ++c) {
            std::vector<std::uint32_t>& out = shown_batch_chunks_[c];
            out.clear();
            const std::size_t last = std::min(count, (c + 1) * kBatches);
            for (std::size_t k = c * kBatches; k < last; ++k) {
                if (shown(draw_batches_[draw_batch_order_[k]])) out.push_back(draw_batch_order_[k]);
            }
        }
    });
    // Primero los de mesh shaders (otra pipeline) y luego los demas, cada grupo en
    // su orden.
    shown_batches_.clear();
    for (const bool mesh : {true, false}) {
        for (std::size_t c = 0; c < chunks; ++c) {
            for (const std::uint32_t b : shown_batch_chunks_[c]) {
                if (draw_batches_[b].mesh == mesh) shown_batches_.push_back(b);
            }
        }
    }
}

void VulkanRenderer::drawGpuClusters(const vk::raii::CommandBuffer& cmd,
                                     std::uint32_t frame_index, std::uint32_t phase) {
    if (prepareClusterDraws(frame_index, phase)) recordClusterBatches(cmd, frame_index, phase, 0, shown_batches_.size());
}

bool VulkanRenderer::prepareClusterDraws(std::uint32_t frame_index, std::uint32_t phase) {
    if (gpu_culling_.clusterCount() == 0) {
        return false;
    }

    const vk::Buffer commands = *gpu_culling_.commands(phase).handle();
    const vk::Buffer counts = *gpu_culling_.counts(phase).handle();

    // v31-hilos: un lote cuya caja (la de todos sus clusteres) cae entera
    // fuera de la vista no se graba: cull.comp prueba cada cluster contra
    // los mismos planos (inFrustum, con la matriz de la camara que lleva el
    // uniform: current_jittered_view_projection_) y en las dos fases no
    // emitiria ninguno. Misma imagen, miles de llamadas menos en una ciudad.
    // core::Frustum (los mismos seis planos, normalizados) con la caja
    // crecida 1 cm por lado: nunca descarta algo que la GPU dibujaria
    // (CramionHilosTests lo compara con inFrustum). CRAMION_BATCH_FRUSTUM=0
    // lo apaga (para comparar).
    // (v42: los busca findShownBatches, una vez para las dos fases.)
    if (shown_batches_list_ != actor_list_serial_ ||
        std::memcmp(&shown_batches_view_, &current_jittered_view_projection_, sizeof(core::Mat4)) != 0) {
        findShownBatches();
    }

    // --- Lotes por mesh shaders (gbuffer_meshlet.task/.mesh + skinned.frag) ---
    // Un grupo de task shader por cluster visible del lote (los cuenta cull.comp):
    // lo parte en meshlets y descarta los que sobran.
    if (shown_batches_.empty()) return false;
    if (draw_batches_[shown_batches_.front()].mesh) {  // (van los primeros)
        // Set 3: comandos y contadores de esta fase (se reescribe si el
        // culling creo buffers nuevos; nunca mientras un frame lo usa).
        const std::size_t set_index = static_cast<std::size_t>(frame_index) * 2 + phase;
        if (mesh_draw_sets_.empty()) {
            const vk::DescriptorPoolSize pool_size{vk::DescriptorType::eStorageBuffer, kMaxFramesInFlight * 2 * 2};
            vk::DescriptorPoolCreateInfo pool_info{};
            pool_info.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet;
            pool_info.maxSets = kMaxFramesInFlight * 2;
            pool_info.setPoolSizes(pool_size);
            mesh_draw_pool_ = vk::raii::DescriptorPool(device_.handle(), pool_info);
            const std::vector<vk::DescriptorSetLayout> layouts(kMaxFramesInFlight * 2,
                                                               *skinned_pass_.meshDrawSetLayout());
            vk::DescriptorSetAllocateInfo alloc{};
            alloc.descriptorPool = *mesh_draw_pool_;
            alloc.setSetLayouts(layouts);
            mesh_draw_sets_ = vk::raii::DescriptorSets(device_.handle(), alloc);
            mesh_draw_buffers_.assign(kMaxFramesInFlight * 2, {vk::Buffer{}, vk::Buffer{}});
        }
        if (mesh_draw_buffers_[set_index][0] != commands || mesh_draw_buffers_[set_index][1] != counts) {
            const std::array<vk::DescriptorBufferInfo, 2> infos = {vk::DescriptorBufferInfo{commands, 0, VK_WHOLE_SIZE},
                                                                   vk::DescriptorBufferInfo{counts, 0, VK_WHOLE_SIZE}};
            std::array<vk::WriteDescriptorSet, 2> writes{};
            for (std::uint32_t i = 0; i < 2; ++i) {
                writes[i].dstSet = *mesh_draw_sets_[set_index];
                writes[i].dstBinding = i;
                writes[i].descriptorType = vk::DescriptorType::eStorageBuffer;
                writes[i].setBufferInfo(infos[i]);
            }
            device_.handle().updateDescriptorSets(writes, nullptr);
            mesh_draw_buffers_[set_index] = {commands, counts};
        }
    }
    return true;
}

// Un tramo de shown_batches_. Lo llaman varios hilos a la vez (solo lee).
void VulkanRenderer::recordClusterBatches(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index, std::uint32_t phase,
                                          std::size_t first, std::size_t last) {
    const vk::Buffer commands = *gpu_culling_.commands(phase).handle();
    const vk::Buffer counts = *gpu_culling_.counts(phase).handle();
    std::size_t at = first;
    if (at < last && draw_batches_[shown_batches_[at]].mesh) {
        const std::size_t set_index = static_cast<std::size_t>(frame_index) * 2 + phase;
        const vk::PipelineLayout layout = *skinned_pass_.meshGeometryLayout();
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *skinned_pass_.meshGeometryPipeline());
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 0, *skin_sets_[frame_index], nullptr);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 3, *mesh_draw_sets_[set_index], nullptr);
        std::uint32_t mesh_model = UINT32_MAX;
        for (; at < last; ++at) {
            const std::uint32_t b = shown_batches_[at];
            const DrawBatch& batch = draw_batches_[b];
            if (!batch.mesh) break;
            const SkinnedModel& model = skinned_models_[batch.model];
            if (batch.model != mesh_model) {
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 2, *model.meshletSet(), nullptr);
                mesh_model = batch.model;
            }
            const SkinnedModel::DrawGroup& group = model.drawGroups()[batch.group];
            const SkinnedModel::Material& material = model.materials()[group.material];
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 1, *model.materialSet(group.material),
                                   nullptr);
            GpuSkinnedPush push{};
            // Donde el raster lleva la matriz del modelo: el lote (gbuffer_meshlet.task).
            push.model.m[0][0] = std::bit_cast<float>(batch.first_slot);
            push.model.m[0][1] = std::bit_cast<float>(batch.capacity);
            push.model.m[0][2] = std::bit_cast<float>(b);
            push.model.m[0][3] = std::bit_cast<float>((batch.closed ? 1u : 0u) | (model.oneBoneMeshlets() ? 2u : 0u));
            push.base_color = material.base_color;
            push.emissive = material.emissive;
            push.material = material.params;
            push.reflectance = material.reflectance;
            push.flags = 1u | material.shader_flags;
            push.pick_id = material.shading;  // modelo de Disney (skinned.frag)
            cmd.pushConstants<GpuSkinnedPush>(layout,
                                              vk::ShaderStageFlagBits::eTaskEXT | vk::ShaderStageFlagBits::eMeshEXT |
                                                  vk::ShaderStageFlagBits::eFragment,
                                              0, push);
            // Tantos grupos como clusteres visibles conto cull.comp.
            cmd.drawMeshTasksIndirectEXT(counts, static_cast<vk::DeviceSize>(b) * GpuCulling::kCountSize, 1, GpuCulling::kCountSize);
        }
    }

    if (at == last) return;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *meshGeometryPipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(), 0,
                           *skin_sets_[frame_index], nullptr);

    // Una llamada por lote (modelo x material, todos los actores juntos):
    // la GPU decide cuantas submallas (y de quien) dibuja, leyendo el
    // contador del lote; cada comando lleva la matriz de su actor.
    std::uint32_t bound_model = UINT32_MAX;
    std::int32_t bound_shader = -1;
    for (; at < last; ++at) {
        const std::uint32_t b = shown_batches_[at];
        const DrawBatch& batch = draw_batches_[b];
        const SkinnedModel& model = skinned_models_[batch.model];
        if (batch.model != bound_model) {
            cmd.bindVertexBuffers(0, *model.vertices().handle(), {0});
            cmd.bindIndexBuffer(*model.indices(batch.lod).handle(), 0, vk::IndexType::eUint32);
            bound_model = batch.model;
        }
        const SkinnedModel::DrawGroup& group = model.drawGroups()[batch.group];
        const SkinnedModel::Material& material = model.materials()[group.material];
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(), 1,
                               *model.materialSet(group.material), nullptr);

        GpuSkinnedPush push{};
        push.model = core::Mat4::identity();
        push.base_color = material.base_color;
        push.emissive = material.emissive;
        push.material = material.params;
        push.reflectance = material.reflectance;
        push.flags = 1u | material.shader_flags;
        push.pick_id = material.shading;  // modelo de Disney (skinned.frag)
        bindMaterialPipeline(cmd, frame_index, material, bound_shader, push, batch.dissolve);
        cmd.pushConstants<GpuSkinnedPush>(*skinned_pass_.geometryLayout(), skinned_pass_.geometryPushStages(), 0,
                                          push);

        const vk::DeviceSize offset = static_cast<vk::DeviceSize>(batch.first_slot) * GpuCulling::kCommandSize;
        if (device_.indirectCountSupported()) {
            cmd.drawIndexedIndirectCount(commands, offset, counts, static_cast<vk::DeviceSize>(b) * GpuCulling::kCountSize,
                                         batch.capacity, GpuCulling::kCommandSize);
        } else {
            // GPU de movil: un comando por llamada; los huecos vacios estan a cero.
            for (std::uint32_t i = 0; i < batch.capacity; ++i) {
                cmd.drawIndexedIndirect(commands, offset + static_cast<vk::DeviceSize>(i) * GpuCulling::kCommandSize, 1,
                                        GpuCulling::kCommandSize);
            }
        }
    }
}

void VulkanRenderer::recordSsaoPass(const vk::raii::CommandBuffer& cmd,
                                    std::uint32_t frame_index) {
    const auto attachments = gbuffer_.colorAttachments();

    // --- El G-buffer pasa de destino de color a textura ---
    // Destinos de color + profundidad + la imagen del SSAO.
    std::array<vk::ImageMemoryBarrier2, GBuffer::kColorAttachmentCount + 2> barriers{};
    for (std::size_t i = 0; i < attachments.size(); ++i) {
        barriers[i] = writtenToSampled(*attachments[i]->handle());
    }

    // --- La profundidad pasa a poder muestrearse ---
    vk::ImageMemoryBarrier2& depth_barrier = barriers[GBuffer::kColorAttachmentCount];
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    depth_barrier.oldLayout = compat::depthAttachmentLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *gbuffer_.depth().handle();
    depth_barrier.subresourceRange =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};

    // --- Y la imagen del SSAO a destino (el frame anterior la leyo) ---
    barriers[GBuffer::kColorAttachmentCount + 1] = discardToAttachment(*ssao_image_.handle());

    pipelineBarrier(cmd, barriers);

    // Apagado (preset Bajo, presupuesto adaptativo, movil) la iluminacion no
    // lo lee (lights.counts.z = 0): las barreras de arriba siguen (el G-buffer
    // pasa a textura aqui), el dibujo no.
    if (!post_.ambient_occlusion || pathTraceReplacesLighting()) return;
    const bool contact = rayTracedGiActive();
    if (contact && !contactOcclusionNow()) return;
    if (contact || gtaoActive()) {
        // GTAO: con TAA o escalado temporal el patron de 4x4 cambia cada
        // frame y la historia lo acumula; si no, fijo (sin parpadeo).
        const bool temporal = upscaling_ && graphics_.upscaler != Upscaler::Fsr1 && !isolated();
        const vk::Extent2D size = ssao_image_.extent();
        GpuGtaoPush push{};
        push.texel = core::Vec2{1.0f / static_cast<float>(std::max(size.width, 1u)),
                                1.0f / static_cast<float>(std::max(size.height, 1u))};
        push.frame = temporal ? static_cast<float>(frame_count_ % 64 + 1) : 0.0f;
        push.radius = 0.6f;  // m, como el SSAO (1 = un bloque)
        if (contact) {
            // Lo de mas lejos y el contraste ya los ponen los rayos.
            push.radius = contact_ao_radius_;
            push.power = 1.0f;
            push.amount = contact_ao_;
        }
        drawFullscreen<GpuGtaoPush>(cmd, gtao_pass_, &ssao_sets_[frame_index], ssao_image_, &push);
        return;
    }
    drawFullscreen<GpuBloomPush>(cmd, ssao_pass_, &ssao_sets_[frame_index], ssao_image_,
                                 nullptr);
}

// --- El volumen del aire (AirVolume.h) ---

// Hasta donde llega (m): lo que pida la niebla por altura, el polvo y el mas
// lejano de los volumenes de niebla (de 25 en 25 m: que el reparto de las
// rebanadas no cambie en cada paso de la camara).
float VulkanRenderer::airReach() const {
    float reach = 0.0f;
    if (post_.volumetric_density > 0.0f) reach = std::clamp(post_.volumetric_max_distance, 1.0f, 500.0f);
    const float fog = std::clamp(post_.fog_volume_distance, 50.0f, 600.0f);
    if (post_.fog_density > 0.0f) reach = std::max(reach, fog);
    float volumes = 0.0f;
    for (const FogVolume& v : fog_volumes_) {
        if (v.density <= 0.0f) continue;
        const auto axis = [&](int i) { return Vec3{v.world.m[i][0], v.world.m[i][1], v.world.m[i][2]}; };
        const float extent = 0.87f * std::max(core::length(axis(0)), std::max(core::length(axis(1)), core::length(axis(2))));
        volumes = std::max(volumes, core::length(axis(3) - camera_position_) + extent);
    }
    if (volumes > 0.0f) reach = std::max(reach, std::min(std::ceil(volumes / 25.0f) * 25.0f, fog));
    return std::max(reach, 20.0f);
}

float VulkanRenderer::airSlices() const {
    if (post_.volumetric_steps >= 32) return static_cast<float>(AirVolume::kSlices);
    return post_.volumetric_steps >= 16 ? 64.0f : 40.0f;
}

// Lo crea la primera vez que hace falta y lo rehace si cambia la resolucion
// interna. Con la GPU parada: los sets que lo leen se reescriben.
void VulkanRenderer::applyAirVolume() {
    if (!air_volume_.available() || !volumetricWanted() || air_volume_.fits(render_extent_)) return;
    device_.waitIdle();
    air_history_valid_ = false;
    try {
        air_volume_.ensure(device_, render_extent_);
    } catch (const std::exception& e) {
        std::cerr << "[Vulkan] Sin el volumen del aire: " << e.what() << " (queda la niebla analitica)\n";
        air_volume_.giveUp();
    }
    updateLightingDescriptors();
    if (device_.rayTracingSupported()) ray_tracing_.setAirVolume(device_, *air_volume_.sampler(), *air_volume_.view());
    transparent_fog_.bindVolume(device_, air_volume_.sampler(), air_volume_.view());
}

void VulkanRenderer::recordVolumetricPass(const vk::raii::CommandBuffer& cmd,
                                          std::uint32_t frame_index) {
    // Va despues del SSAO y la GI: la profundidad y las cascadas ya son
    // texturas. Con la luz volumetrica apagada, o sin niebla, polvo ni
    // volumenes de niebla, no se calcula (nadie lo lee: environment.y = 0).
    if (!volumetricActive()) {
        if (!isolated()) air_history_valid_ = false;
        return;
    }
    const auto lin = [](float c) { return std::pow(std::clamp(c, 0.0f, 1.0f), 2.2f); };
    // Parte de una baldosa de ruido en la que cae una coordenada (0..1): el
    // ruido va anclado al mundo, no al origen flotante.
    const auto tile = [](double v) { return static_cast<float>(v - std::floor(v)); };
    const double time = weather_time_;

    // Volumenes de niebla locales: mundo -> local y el color en lineal.
    GpuFogVolumes fog{};
    for (const FogVolume& v : fog_volumes_) {
        if (fog.count[0] >= kMaxFogVolumes || v.density <= 0.0f) continue;
        GpuFogVolume& g = fog.volumes[fog.count[0]++];
        g.to_local = core::inverse(v.world);
        g.color_density = Vec4{lin(v.color.x), lin(v.color.y), lin(v.color.z), v.density};
        // Cuatro grumos por baldosa: el grumo mide 1 / noise_scale metros.
        const double tiles = std::max(v.noise_scale, 0.001f) * 0.25;
        g.params = Vec4{static_cast<float>(v.shape), std::clamp(v.edge_falloff, 0.0f, 1.0f),
                        std::clamp(v.noise, 0.0f, 1.0f), static_cast<float>(tiles)};
        const auto side = [&](int i) { return core::length(Vec3{v.world.m[i][0], v.world.m[i][1], v.world.m[i][2]}); };
        g.shape = Vec4{std::clamp(v.height_fade, 0.0f, 1.0f), std::min(side(0), std::min(side(1), side(2))), 0.0f, 0.0f};
        g.noise_offset = Vec4{tile(world_origin_[0] * tiles + 0.0275 * time), tile(world_origin_[1] * tiles + 0.0075 * time),
                              tile(world_origin_[2] * tiles + 0.0175 * time), 0.0f};
    }
    fog_volume_buffers_[frame_index].write(&fog, sizeof(fog));

    // El tramo con polvo lo elige el post-procesado (60 m por defecto).
    GpuVolumetricPush push{};
    const float dust_max = std::clamp(post_.volumetric_max_distance, 1.0f, 500.0f);
    const float dust_min = std::clamp(post_.volumetric_min_distance, 0.0f, dust_max - 0.5f);
    push.params = Vec4{std::max(post_.volumetric_density, 0.0f), post_.volumetric_anisotropy, 0.0f, 0.0f};
    // x = 1: el cielo que ve cada punto viene del path tracing en tiempo real
    // (recordPathTraceRealtimePass), con el ruido de un camino por pixel.
    // y = 1: sin luces puntuales ni focos (palanca Volumetric al maximo: solo
    // el sol y el cielo; con muchas luces eran casi todo el coste).
    push.quality = Vec4{rr_guides_this_frame_ ? 1.0f : 0.0f, post_.volumetric_local_lights ? 0.0f : 1.0f, dust_min, dust_max};

    // --- Historia ---
    // El peso de lo nuevo sale del tiempo, no de los frames: a 30 y a 60 por
    // segundo la luz del aire tarda lo mismo en seguir a lo que se mueve.
    const bool main_view = !isolated();
    const bool history = main_view && air_history_valid_;
    constexpr float kSettleSeconds = 0.16f;
    const float dt = std::clamp(frame_delta_seconds_, 0.001f, 0.25f);
    const float reach = airReach();
    const float slices = airSlices();

    GpuAirVolume air{};
    air.previous_view_projection = air_previous_view_projection_;
    air.previous_camera = toVec4(air_previous_camera_, history ? 1.0f : 0.0f);
    air.grid = Vec4{reach, slices, air_previous_reach_, air_previous_slices_};
    std::uint32_t turns = 1;
    if (main_view) {
        // Lo que cuesta, por segundo y no por frame: a 60 se hacen todas las
        // rebanadas en cada uno; a 120, la mitad en cada uno, y se ve lo mismo.
        constexpr float kAllSeconds = 1.0f / 60.0f;
        air_seconds_ += (dt - air_seconds_) * 0.05f;  // (sin saltar de uno a otro con cada tiron)
        if (air_turns_ > 0) turns = static_cast<std::uint32_t>(std::min(air_turns_, 4));
        else turns = static_cast<std::uint32_t>(std::clamp(std::floor(kAllSeconds / std::max(air_seconds_, 0.001f) + 0.35f), 1.0f, 4.0f));
        air_turn_ = air_turn_ + 1 < turns ? air_turn_ + 1 : 0;
        // Donde se mira dentro de cada celda: la sucesion R3 (Roberts, 2018),
        // que reparte por igual cualquier tramo seguido de visitas.
        if (air_turn_ == 0) ++air_frame_;
        const double n = static_cast<double>(air_frame_ % 65536u);
        air.jitter = Vec4{tile(0.5 + n * 0.8191725133961645), tile(0.5 + n * 0.6710436067037893),
                          tile(n * 0.5497004779019703),
                          std::clamp(1.0f - std::exp(-dt * static_cast<float>(turns) / kSettleSeconds), 0.04f, 0.6f)};
    }

    // --- Niebla por altura ---
    const float fog_min = std::max(post_.fog_min_distance, 0.0f);
    const float fog_max = post_.fog_max_distance > 0.0f ? std::max(post_.fog_max_distance, fog_min) : 1.0e9f;
    air.fog = Vec4{std::max(post_.fog_density, 0.0f), std::max(post_.fog_height_falloff, 0.0001f),
                   static_cast<float>(static_cast<double>(post_.fog_base_height) - world_origin_[1]),
                   std::clamp(post_.fog_sky, 0.0f, 1.0f)};
    air.fog_span = Vec4{fog_min, fog_max, main_view ? 1.0f : 0.0f, static_cast<float>(turns + 8 * (main_view ? air_turn_ : 0u))};
    air.fog_color = Vec4{lin(post_.fog_color.x), lin(post_.fog_color.y), lin(post_.fog_color.z),
                         std::clamp(post_.fog_anisotropy, 0.0f, 0.95f)};
    // Una baldosa del ruido grande son ocho bancos, y la del fino la quinta
    // parte; aplastados a la mitad (los bancos son mas anchos que altos).
    constexpr double kFlat = 2.0;
    const double large = 1.0 / (8.0 * std::clamp(post_.fog_bank_size, 1.0f, 5000.0f));
    const double fine = large * 5.0;
    air.banks = Vec4{std::clamp(post_.fog_banks, 0.0f, 1.0f), static_cast<float>(large), static_cast<float>(fine),
                     static_cast<float>(kFlat)};
    // El fino va un tercio mas deprisa: los jirones se deshacen y se rehacen.
    const auto drifted = [&](int axis, double speed) { return world_origin_[axis] - speed * fog_wind_offset_[axis]; };
    air.noise_large = Vec4{tile(drifted(0, 1.0) * large), tile(drifted(1, 1.0) * kFlat * large),
                           tile(drifted(2, 1.0) * large), 0.0f};
    air.noise_fine = Vec4{tile(drifted(2, 1.35) * fine), tile(drifted(1, 1.35) * kFlat * fine),
                          tile(drifted(0, 1.35) * fine), 0.0f};  // (se lee con los ejes cambiados: zyx)
    air.noise_dust = Vec4{tile(world_origin_[0] * 0.175 + 0.0175 * time), tile(world_origin_[1] * 0.175 + 0.005 * time),
                          tile(world_origin_[2] * 0.175 + 0.0125 * time), 0.0f};

    air_volume_.record(device_, cmd, frame_index, air, push, main_view);
    if (main_view) {
        air_previous_view_projection_ = camera_view_projection_;
        air_previous_camera_ = camera_position_;
        air_previous_reach_ = reach;
        air_previous_slices_ = slices;
        air_history_valid_ = true;
    }
}

// Sombras por rayos de las luces locales (rt_shadows.comp): en cada pixel,
// un rayo de sombra hacia un punto al azar de la bombilla de cada una de las 4
// luces que mas le aportan. La iluminacion lo lee (binding 25) y lo suaviza
// con los vecinos. Solo con rayos por hardware, en la vista de pantalla y si
// hay luces locales con sombra.
void VulkanRenderer::recordRtShadowPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    // Solo la vista principal (o cada ojo de VR): la segunda vista del editor
    // no lee la mascara (su iluminacion va sin sombras por rayos) y su
    // acumulacion pisaba la historia de la principal con otra camara.
    rt_shadows_this_frame_ = rt_shadows_planned_ && !isolated();
    if (!rt_shadows_this_frame_) {
        // Lo acumulado se queda viejo (la camara sigue moviendose).
        if (!isolated()) rt_shadow_history_valid_ = false;
        return;
    }

    // (La lee el filtro temporal del frame anterior, en compute.)
    pipelineBarrier(cmd, colorBarrier(*rt_shadow_mask_.handle(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                      vk::ImageLayout::eGeneral,
                                      vk::PipelineStageFlagBits2::eFragmentShader |
                                          vk::PipelineStageFlagBits2::eComputeShader,
                                      vk::AccessFlagBits2::eShaderSampledRead,
                                      vk::PipelineStageFlagBits2::eComputeShader,
                                      vk::AccessFlagBits2::eShaderStorageWrite));
    // El compute lee el G-buffer (como la GI).
    memoryBarrier(cmd,
                  vk::PipelineStageFlagBits2::eLateFragmentTests | vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                  vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentWrite,
                  vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderSampledRead);
    RayTracing::Push push{};
    push.previous_view_projection = previous_view_projection_;
    // x: numero de frame (el mismo en los dos ojos de VR: la acumulacion es
    // por ojo); z: que se traza (1 = luces locales, 2 = sol).
    // Capas con sombra (RM2-capas, scene::rtShadowLayerPush): en z, si los
    // bloques hacen sombra del sol y de las luces locales con capas propias y
    // que focos las tienen; en y, w, que puntuales. Sin capas propias en
    // ninguna luz, como antes (y = w = 0).
    const scene::RtShadowLayerPush layer_push = scene::rtShadowLayerPush(
        rt_shadow_flags_, rt_layer_points_, rt_layer_spots_, !scene::layersVisible(voxel_layers_, sun_shadow_layers_),
        !rt_shadow_layers_.castsLocal(voxel_layers_));
    push.params = Vec4{static_cast<float>(noise_frame_ % 1024), static_cast<float>(layer_push.y),
                       static_cast<float>(layer_push.z), static_cast<float>(layer_push.w)};
    // (La matriz no la usa rt_shadows.comp: su primera columna lleva desde donde
    // dan los rayos la sombra de los arboles -donde se acaba su mapa- y el
    // radio del sol.)
    push.previous_view_projection.m[0][0] =
        foliage_shadows_ && foliage_settings_wanted_.cast_shadows
            ? std::min(foliageShadowReach(), cascades_.shadowDistance() * 0.85f)
            : 0.0f;
    push.previous_view_projection.m[0][1] = path_tracing_sun_angle_ * 0.5f * std::numbers::pi_v<float> / 180.0f;
    ray_tracing_.record(cmd, frame_index, RayTracing::Pass::Shadows, rt_shadow_mask_.extent(), push);
    pipelineBarrier(cmd, colorBarrier(*rt_shadow_mask_.handle(), vk::ImageLayout::eGeneral,
                                      vk::ImageLayout::eShaderReadOnlyOptimal,
                                      vk::PipelineStageFlagBits2::eComputeShader,
                                      vk::AccessFlagBits2::eShaderStorageWrite,
                                      vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eFragmentShader,
                                      vk::AccessFlagBits2::eShaderSampledRead));

    // --- Acumulacion temporal (rt_shadow_temporal.comp) ---
    // Lo que leyo la iluminacion del frame anterior (la acumulada) y la copia a
    // la historia tienen que haber terminado antes de reescribirlas.
    memoryBarrier(cmd,
                  vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eCopy |
                      vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eTransferRead |
                      vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eShaderStorageWrite,
                  vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite);
    GiTemporalPush temporal{};
    temporal.previous_view_projection = history_jittered_view_projection_;  // con jitter, como la historia
    temporal.params = Vec4{rt_shadow_history_valid_ ? 1.0f : 0.0f, kRtShadowMinAlpha, 0.0f, 0.0f};
    const vk::Extent2D extent = rt_shadow_accum_.extent();
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *rt_shadow_temporal_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *rt_shadow_temporal_pass_.layout(), 0,
                           *rt_shadow_temporal_sets_[frame_index + eyeSet() * kMaxFramesInFlight], nullptr);
    cmd.pushConstants<GiTemporalPush>(*rt_shadow_temporal_pass_.layout(), vk::ShaderStageFlagBits::eCompute, 0,
                                      temporal);
    cmd.dispatch((extent.width + 7) / 8, (extent.height + 7) / 8, 1);

    // La acumulada es la historia del frame siguiente (las dos en General).
    // (eTransferWrite: la copia pisa la del frame anterior.)
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
                  vk::PipelineStageFlagBits2::eCopy,
                  vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eTransferWrite);
    vk::ImageCopy region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.dstSubresource = region.srcSubresource;
    region.extent = vk::Extent3D{extent.width, extent.height, 1};
    cmd.copyImage(*rt_shadow_accum_.handle(), vk::ImageLayout::eGeneral, *rt_shadow_history_.handle(),
                  vk::ImageLayout::eGeneral, region);

    // --- Filtro espacial de la penumbra (rt_shadow_spatial.comp) ---
    // Lee la historia recien copiada (sin filtrar: lo filtrado no se
    // realimenta) y el radio de la temporal; reescribe la acumulada donde
    // filtra y guarda la profundidad que leera la temporal del frame siguiente.
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eCopy,
                  vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eTransferWrite,
                  vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *rt_shadow_spatial_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *rt_shadow_spatial_pass_.layout(), 0,
                           *rt_shadow_spatial_sets_[frame_index + eyeSet() * kMaxFramesInFlight], nullptr);
    cmd.dispatch((extent.width + 7) / 8, (extent.height + 7) / 8, 1);

    // La iluminacion lee la acumulada; el filtro del frame siguiente, la historia.
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eCopy,
                  vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eTransferWrite,
                  vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderSampledRead);
    rt_shadow_history_valid_ = true;
}

// Filtro de los reflejos por rayos: acumulacion temporal con historia por
// pixel (rt_reflection_temporal.comp) y cuatro pasadas espaciales a la medida
// del lobulo de la rugosidad (rt_reflection_atrous.comp). La ultima escribe ssr_image_ (lo
// que lee la iluminacion), que queda como textura.
void VulkanRenderer::recordRtReflectionFilter(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const vk::Extent2D extent = rt_reflection_temporal_.extent();
    // ssr_raw_ ya esta como textura; ssr_image_ se sobrescribe entera (lo de
    // antes no importa) y lo que leyeron/copiaron los frames anteriores tiene
    // que haber terminado.
    pipelineBarrier(cmd, colorBarrier(*ssr_image_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                                      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eCopy,
                                      vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eTransferRead,
                                      vk::PipelineStageFlagBits2::eComputeShader,
                                      vk::AccessFlagBits2::eShaderStorageWrite));
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eCopy,
                  vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite |
                      vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eTransferWrite,
                  vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite);
    const auto dispatch = [&](const ComputePass& pass, const vk::raii::DescriptorSet& set, const auto& constants) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pass.pipeline());
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pass.layout(), 0, *set, nullptr);
        cmd.pushConstants<std::decay_t<decltype(constants)>>(*pass.layout(), vk::ShaderStageFlagBits::eCompute, 0,
                                                             constants);
        cmd.dispatch((extent.width + 7) / 8, (extent.height + 7) / 8, 1);
        memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
                      vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eCopy,
                      // (eTransferWrite: las copias a la historia pisan las del frame anterior.)
                      vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eTransferRead |
                          vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eShaderStorageWrite);
    };

    GiTemporalPush temporal{};
    temporal.previous_view_projection = history_jittered_view_projection_;  // con jitter, como la historia
    temporal.params = Vec4{rt_reflection_history_valid_ ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    dispatch(rt_reflection_temporal_pass_, rt_reflection_temporal_sets_[frame_index + eyeSet() * kMaxFramesInFlight],
             temporal);

    // Lo acumulado (sin el filtro espacial: no se emborrona frame a frame) es
    // la historia del siguiente.
    vk::ImageCopy region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.dstSubresource = region.srcSubresource;
    region.extent = vk::Extent3D{extent.width, extent.height, 1};
    cmd.copyImage(*rt_reflection_temporal_.handle(), vk::ImageLayout::eGeneral, *rt_reflection_history_.handle(),
                  vk::ImageLayout::eGeneral, region);
    cmd.copyImage(*rt_reflection_moments_.handle(), vk::ImageLayout::eGeneral,
                  *rt_reflection_moments_history_.handle(), vk::ImageLayout::eGeneral, region);
    rt_reflection_history_valid_ = true;
    // El a trous usa rt_reflection_temporal_ como ping-pong (pasadas 1 y 3):
    // la copia a la historia tiene que haberla leido antes.
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead,
                  vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite);

    for (std::uint32_t iteration = 0; iteration < kReflectionAtrousIterations; ++iteration) {
        ReflectionAtrousPush atrous{};
        atrous.step = 1 << iteration;
        atrous.last = iteration + 1 == kReflectionAtrousIterations ? 1 : 0;
        dispatch(rt_reflection_atrous_pass_, rt_reflection_atrous_sets_[frame_index * kReflectionAtrousIterations + iteration],
                 atrous);
    }
    // Las copias a la historia, antes del filtro del frame siguiente.
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite,
                  vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderSampledRead);
    // ssr_image_ a textura para la iluminacion (recordLightingPass lo sabe).
    pipelineBarrier(cmd, colorBarrier(*ssr_image_.handle(), vk::ImageLayout::eGeneral,
                                      vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eComputeShader,
                                      vk::AccessFlagBits2::eShaderStorageWrite,
                                      vk::PipelineStageFlagBits2::eFragmentShader,
                                      vk::AccessFlagBits2::eShaderSampledRead));
    ssr_image_from_compute_ = true;
}

void VulkanRenderer::recordSsgiPass(const vk::raii::CommandBuffer& cmd,
                                    std::uint32_t frame_index) {
    // GI horneada: las sondas en lugar de los rayos o el SSGI.
    const bool baked = bakedGiActive() && !simpleLighting();  // UNLIT, PSX: su iluminacion no la lee
    const bool ray_traced = !baked && rayTracingActive() && !isolated();
    // La historia HDR (ssr_pyramids_) vale como frame anterior: existe y el
    // frame anterior la guardo (con todo apagado no se copia).
    const bool history = scene_history_valid_ && !scene_history_stale_;

    // GI apagada (preset Bajo, presupuesto adaptativo, movil): la iluminacion
    // no la lee (lights.counts.w = 0) y sus imagenes siguen en General, asi
    // que no se calcula. Eran 0.7 ms por frame (SSGI + filtro SVGF) para nada,
    // justo en los PC de gama baja. Con rayos sigue: su cache de radiancia la
    // leen tambien los reflejos.
    // Con el path tracing pintando la vista, tampoco (se sobrescribiria).
    // (La historia que leen el SSR y la GI es otra imagen, siempre como
    // textura: la imagen HDR ya no hace falta pasarla a textura aqui.)
    // Con rayos y la GI apagada solo hace falta por la cache de radiancia, que
    // leen los reflejos por rayos: sin ellos (solo sombras RT) eran 1-3 ms de
    // rayos de GI y de CacheResolve para nada.
    const bool cache_needed = ray_traced && post_.reflections;
    if ((!post_.global_illumination && !baked && !cache_needed) || pathTraceReplacesLighting()) {
        if (!isolated()) {
            gi_filter_history_valid_ = false;  // al volver, sin la luz de hace rato
            ssr_history_ready_ = history;
            scene_history_valid_ = true;
        }
        return;
    }

    // La superficie de cada pixel de media resolucion en un solo texel: la leen
    // el trazado, el filtro y la ampliacion en la iluminacion. (Con los rayos solo
    // por la cache de radiancia no la lee nadie.)
    if (post_.global_illumination || baked) {
        // Lo que la leyo en el frame anterior ha terminado, y el G-buffer esta
        // listo para compute.
        memoryBarrier(cmd,
                      vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader |
                          vk::PipelineStageFlagBits2::eLateFragmentTests |
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                      vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                          vk::AccessFlagBits2::eColorAttachmentWrite,
                      vk::PipelineStageFlagBits2::eComputeShader,
                      vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderStorageWrite);
        const vk::Extent2D guide = gi_guide_.extent();
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *gi_guide_pass_.pipeline());
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *gi_guide_pass_.layout(), 0,
                               *gi_guide_sets_[frame_index], nullptr);
        cmd.dispatch((guide.width + 7) / 8, (guide.height + 7) / 8, 1);
        memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderStorageWrite,
                      vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eFragmentShader,
                      vk::AccessFlagBits2::eShaderSampledRead);
        markDetail(cmd, frame_index, "GI: guia");
    }

    // Con rayos, la imagen la escribe un compute shader (layout General).
    std::vector<vk::ImageMemoryBarrier2> barriers = {
        ray_traced ? colorBarrier(*gi_raw_.handle(), vk::ImageLayout::eUndefined,
                                  vk::ImageLayout::eGeneral,
                                  vk::PipelineStageFlagBits2::eFragmentShader,
                                  vk::AccessFlagBits2::eShaderSampledRead,
                                  vk::PipelineStageFlagBits2::eComputeShader,
                                  vk::AccessFlagBits2::eShaderStorageWrite)
                   : discardToAttachment(*gi_raw_.handle())};
    pipelineBarrier(cmd, barriers);

    // Las caras de la sonda no tienen frame anterior (la imagen HDR es la de
    // la pantalla): solo la visibilidad del cielo, sin luz rebotada.
    GpuSsgiPush push{};
    // La historia HDR (ssr_pyramids_) y la vista-proyeccion, con su jitter,
    // con la que se dibujo.
    push.previous_view_projection = scene_history_view_projection_;
    push.params = Vec4{history && !isolated() ? 1.0f : 0.0f, 1.0f, 0.0f, 0.0f};
    // Rayos distintos cada frame, y la sonda para lo que no esta en pantalla
    // (con el mismo fundido entre cubos que la iluminacion, por la confianza
    // en cada uno). Con el centro de cada cubo: desde ahi se mira hacia un
    // punto golpeado que no estaba en el frame anterior.
    push.extra.x = static_cast<float>(noise_frame_ % 64);
    if (probe_enabled_ && probe_ready_ && !capturing_) {
        const std::uint32_t previous = 1 - probe_cube_;
        const float current_weight = probe_fade_ * probe_trust_[probe_cube_];
        const float previous_weight = probe_fade_ < 1.0f ? (1.0f - probe_fade_) * probe_trust_[previous] : 0.0f;
        (probe_cube_ == 0 ? push.extra.y : push.extra.z) = current_weight;
        (previous == 0 ? push.extra.y : push.extra.z) = previous_weight;
        for (std::uint32_t cube = 0; cube < ReflectionProbe::kCubeCount; ++cube) {
            push.probe_center[cube] = toVec4(probe_centers_[cube], 0.0f);
        }
    }

    vk::ImageMemoryBarrier2 raw_to_sampled = writtenToSampled(*gi_raw_.handle());
    if (ray_traced) {
        // El compute lee el G-buffer (profundidad y normales), la imagen
        // anterior y el entorno del IBL, que hasta aqui solo se prepararon
        // para los fragment shaders.
        memoryBarrier(cmd,
                      vk::PipelineStageFlagBits2::eLateFragmentTests |
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput |
                          vk::PipelineStageFlagBits2::eComputeShader,
                      vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                          vk::AccessFlagBits2::eColorAttachmentWrite |
                          vk::AccessFlagBits2::eShaderStorageWrite,
                      vk::PipelineStageFlagBits2::eComputeShader,
                      vk::AccessFlagBits2::eShaderSampledRead |
                          vk::AccessFlagBits2::eShaderStorageRead);

        RayTracing::Push rt_push{};
        // La historia HDR (lo que se ve en pantalla) con la vista-proyeccion,
        // con su jitter, con la que se dibujo.
        rt_push.previous_view_projection = scene_history_view_projection_;
        rt_push.params = Vec4{static_cast<float>(noise_frame_ % 64), history ? 1.0f : 0.0f, 0.0f, 0.0f};
        ray_tracing_.record(cmd, frame_index, RayTracing::Pass::Gi, gi_raw_.extent(), rt_push);
        // La cache de radiancia en el mundo: las muestras de este frame a su
        // media (la leen los rayos de los reflejos y la GI del siguiente). y:
        // segundos desde la anterior (lo que envejecen las entradas sin
        // muestras; 0 en el segundo ojo de VR, el mismo instante).
        RayTracing::Push resolve_push = rt_push;
        resolve_push.params.y = frame_delta_seconds_;
        ray_tracing_.record(cmd, frame_index, RayTracing::Pass::CacheResolve, RayTracing::cacheResolveExtent(),
                            resolve_push);

        raw_to_sampled = colorBarrier(*gi_raw_.handle(), vk::ImageLayout::eGeneral,
                                      vk::ImageLayout::eShaderReadOnlyOptimal,
                                      vk::PipelineStageFlagBits2::eComputeShader,
                                      vk::AccessFlagBits2::eShaderStorageWrite,
                                      vk::PipelineStageFlagBits2::eComputeShader,
                                      vk::AccessFlagBits2::eShaderSampledRead);
        // GI apagada con rayos: los rayos corren solo por la cache de
        // radiancia (la leen los reflejos); la iluminacion no lee la GI, asi
        // que el filtro SVGF (temporal, cinco a trous y la copia de los
        // momentos) sobra.
        if (!post_.global_illumination) {
            pipelineBarrier(cmd, raw_to_sampled);
            if (!isolated()) {
                gi_filter_history_valid_ = false;
                ssr_history_ready_ = history;
                scene_history_valid_ = true;
            }
            return;
        }
    } else if (baked) {
        // Sondas dinamicas (DDGI): unas cuantas se rehacen con rayos antes de usarlas.
        // VR: solo en el primer ojo (el buffer de sondas es uno: el segundo ojo
        // rehacia otras n a mitad de frame, cada ojo con otra luz y el doble
        // de coste). Semilla de noise_frame_ (la misma en los dos ojos).
        if (dynamicProbesActive() && !xrSecondEye()) {
            RayTracing::Push probe_push{};
            const std::uint32_t n = std::min(dynamic_probes_per_frame_, baked_probe_count_);
            probe_push.params = Vec4{static_cast<float>(noise_frame_ % 1024), static_cast<float>(dynamic_probe_cursor_),
                                     static_cast<float>(n), 0.85f};
            ray_tracing_.recordProbeUpdate(cmd, frame_index, *probe_update_layout_, *probe_update_sets_[0], probe_push, n);
            dynamic_probe_cursor_ = (dynamic_probe_cursor_ + n) % std::max(baked_probe_count_, 1u);
        }
        drawFullscreen(cmd, baked_gi_pass_, &baked_gi_sets_[frame_index], gi_raw_, &push);
        // Sin sondas dinamicas la GI horneada ya es estable y suave (sondas y
        // lightmap de superficie interpolados, sin ruido de rayos): el filtro
        // SVGF (temporal, cinco a trous y la copia de los momentos) era el
        // ~85-90 % del pase para nada (en una GTX 1050 a resolucion nativa,
        // de ~20 a 2-3 ms). Se copia tal cual a gi_image_, lo que lee la
        // iluminacion: mismo tamano (media resolucion) y formato (kHdrFormat).
        // Un solo camino para las dos GI horneadas (F1-6 y PLAN-LIGHTMAPS
        // 0.1): sondas y .crbake con lightmaps pasan por baked_gi_pass_.
        if (!dynamicProbesActive()) {
            const vk::Extent2D half = gi_image_.extent();
            const std::vector<vk::ImageMemoryBarrier2> to_copy = {
                colorBarrier(*gi_raw_.handle(), vk::ImageLayout::eColorAttachmentOptimal,
                             vk::ImageLayout::eTransferSrcOptimal,
                             vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                             vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
                             vk::AccessFlagBits2::eTransferRead),
                // Lo del frame anterior (la iluminacion la leyo; o el filtro
                // la escribio, si antes habia sondas dinamicas) ha terminado.
                colorBarrier(*gi_image_.handle(), vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral,
                             vk::PipelineStageFlagBits2::eFragmentShader |
                                 vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eCopy,
                             vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite |
                                 vk::AccessFlagBits2::eTransferWrite,
                             vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite)};
            pipelineBarrier(cmd, to_copy);
            vk::ImageCopy region{};
            region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
            region.dstSubresource = region.srcSubresource;
            region.extent = vk::Extent3D{half.width, half.height, 1};
            cmd.copyImage(*gi_raw_.handle(), vk::ImageLayout::eTransferSrcOptimal, *gi_image_.handle(),
                          vk::ImageLayout::eGeneral, region);
            // gi_image_ para la iluminacion; gi_raw_ como textura, como en los
            // otros caminos (el discardToAttachment del frame siguiente espera
            // a los fragment shaders y, por encadenado, a esta copia).
            const std::vector<vk::ImageMemoryBarrier2> after_copy = {
                colorBarrier(*gi_raw_.handle(), vk::ImageLayout::eTransferSrcOptimal,
                             vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
                             vk::AccessFlagBits2::eTransferRead, vk::PipelineStageFlagBits2::eFragmentShader,
                             vk::AccessFlagBits2::eShaderSampledRead),
                colorBarrier(*gi_image_.handle(), vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral,
                             vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite,
                             vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                             vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eShaderRead)};
            pipelineBarrier(cmd, after_copy);
            if (!isolated()) {
                gi_filter_history_valid_ = false;  // si vuelve el filtro, sin historia vieja
                ssr_history_ready_ = history;
                scene_history_valid_ = true;
            }
            return;
        }
        raw_to_sampled.dstStageMask = vk::PipelineStageFlagBits2::eComputeShader;
    } else {
        drawFullscreen(cmd, ssgi_pass_, &ssgi_sets_[frame_index], gi_raw_, &push);
        raw_to_sampled.dstStageMask = vk::PipelineStageFlagBits2::eComputeShader;
    }

    // --- Filtro SVGF: acumulacion temporal + a trous (compute) ---
    // Lo del frame anterior (la iluminacion leyo el resultado, las copias de
    // historia) tiene que haber terminado antes de reescribirlo; y el
    // G-buffer, estar listo para leerse desde compute.
    pipelineBarrier(cmd, raw_to_sampled);
    memoryBarrier(cmd,
                  vk::PipelineStageFlagBits2::eFragmentShader |
                      vk::PipelineStageFlagBits2::eComputeShader |
                      vk::PipelineStageFlagBits2::eCopy |
                      vk::PipelineStageFlagBits2::eLateFragmentTests |
                      vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                  vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite |
                      vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eTransferWrite |
                      vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                      vk::AccessFlagBits2::eColorAttachmentWrite,
                  vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite);

    markDetail(cmd, frame_index, "GI: trazado");
    const vk::Extent2D half = gi_temporal_.extent();
    const auto dispatch = [&](const ComputePass& pass, const vk::raii::DescriptorSet& set,
                              const auto& constants) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pass.pipeline());
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pass.layout(), 0, *set,
                               nullptr);
        cmd.pushConstants<std::decay_t<decltype(constants)>>(
            *pass.layout(), vk::ShaderStageFlagBits::eCompute, 0, constants);
        cmd.dispatch((half.width + 7) / 8, (half.height + 7) / 8, 1);
        memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader,
                      vk::AccessFlagBits2::eShaderWrite,
                      vk::PipelineStageFlagBits2::eComputeShader |
                          vk::PipelineStageFlagBits2::eFragmentShader |
                          vk::PipelineStageFlagBits2::eCopy,
                      // (eTransferWrite: la copia a la historia pisa la del frame anterior.)
                      vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite |
                          vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eTransferWrite);
    };

    // Las caras de la sonda no usan la historia (es de la camara de pantalla).
    // (Su historia es de esta vista: en VR, de este ojo.)
    GiTemporalPush temporal{};
    temporal.previous_view_projection = history_jittered_view_projection_;  // con jitter, como la historia
    temporal.params = Vec4{gi_filter_history_valid_ && !isolated() ? 1.0f : 0.0f, 0.0f, 0.0f,
                           0.0f};
    dispatch(gi_temporal_pass_, gi_temporal_sets_[frame_index + eyeSet() * kMaxFramesInFlight], temporal);
    markDetail(cmd, frame_index, "GI: temporal");

    // Cadenas del filtro espacial por hueco de frame: 0 = la vista (ojo
    // izquierdo), 1 = caras de la sonda (no tocan la historia), 2 = ojo derecho.
    const std::uint32_t variant = isolated() ? 1u : eye_state_swapped_ ? 2u : 0u;
    const std::uint32_t chain = (frame_index * 3 + variant) * kGiAtrousIterations;
    for (std::uint32_t iteration = 0; iteration < kGiAtrousIterations; ++iteration) {
        GiAtrousPush atrous{};
        atrous.step = 1 << iteration;
        dispatch(gi_atrous_pass_, gi_atrous_sets_[chain + iteration], atrous);
    }

    if (!isolated()) {
        // Momentos de este frame -> los del siguiente (el color ya quedo en
        // gi_history_ en la primera pasada espacial).
        vk::ImageCopy region{};
        region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.dstSubresource = region.srcSubresource;
        region.extent = vk::Extent3D{half.width, half.height, 1};
        cmd.copyImage(*gi_moments_.handle(), vk::ImageLayout::eGeneral,
                      *gi_moments_history_.handle(), vk::ImageLayout::eGeneral, region);
        memoryBarrier(cmd, vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite,
                      vk::PipelineStageFlagBits2::eComputeShader,
                      vk::AccessFlagBits2::eShaderRead);
        gi_filter_history_valid_ = true;
    }

    if (isolated()) {
        return;
    }

    // El SSR de este frame puede leer la imagen anterior solo si ya existia.
    ssr_history_ready_ = history;

    scene_history_valid_ = true;
}

void VulkanRenderer::recordSsrPass(const vk::raii::CommandBuffer& cmd,
                                   std::uint32_t frame_index) {
    // Con los reflejos apagados tampoco se trazan: el compute no corre y la
    // imagen se deja vacia como con el SSR. Con el path tracing pintando la
    // vista, como apagados (se sobrescribirian).
    const bool reflections = post_.reflections && !pathTraceReplacesLighting();
    const bool ray_traced = rayTracingActive() && !isolated() && reflections;
    vk::ImageMemoryBarrier2 raw_to_sampled = writtenToSampled(*ssr_raw_.handle());
    ssr_image_from_compute_ = false;
    ssr_skipped_ = false;

    // Path tracing en tiempo real: los reflejos vienen en el camino y
    // ssr_image_ la escribe el (recordPathTraceRealtimePass).
    if (pathTracingRealtimeNow()) {
        rt_reflection_history_valid_ = false;
        ssr_zeroed_ = false;
        return;
    }

    // Reflejos apagados (preset Bajo, presupuesto adaptativo, movil): el SSR
    // escribe ceros y la iluminacion usa el entorno. Con la imagen ya a ceros
    // no hace falta repetirlo cada frame: eran dos pasadas a pantalla
    // completa, en los PC que menos pueden.
    // (Las vistas aisladas siempre lo escriben con ceros: no lo estropean.)
    if (!reflections && !isolated() && ssr_zeroed_) {
        ssr_skipped_ = true;
        rt_reflection_history_valid_ = false;  // al volver, sin reflejos de hace rato
        return;
    }

    if (ray_traced) {
        pipelineBarrier(cmd, colorBarrier(*ssr_raw_.handle(), vk::ImageLayout::eUndefined,
                                          vk::ImageLayout::eGeneral,
                                          vk::PipelineStageFlagBits2::eFragmentShader |
                                              vk::PipelineStageFlagBits2::eComputeShader,
                                          vk::AccessFlagBits2::eShaderSampledRead,
                                          vk::PipelineStageFlagBits2::eComputeShader,
                                          vk::AccessFlagBits2::eShaderStorageWrite));
        RayTracing::Push rt_push{};
        // La historia HDR con la vista-proyeccion (con su jitter) con la que
        // se dibujo, como el SSR.
        rt_push.previous_view_projection = scene_history_view_projection_;
        rt_push.params = Vec4{static_cast<float>(noise_frame_ % 64),
                              ssr_history_ready_ ? 1.0f : 0.0f, 0.0f, 0.0f};
        ray_tracing_.record(cmd, frame_index, RayTracing::Pass::Reflections, ssr_raw_.extent(),
                            rt_push);
        // Lo lee su filtro (compute): acumulacion temporal + a trous, que
        // escriben ssr_image_ directamente (sin el filtro del SSR).
        pipelineBarrier(cmd, colorBarrier(*ssr_raw_.handle(), vk::ImageLayout::eGeneral,
                                          vk::ImageLayout::eShaderReadOnlyOptimal,
                                          vk::PipelineStageFlagBits2::eComputeShader,
                                          vk::AccessFlagBits2::eShaderStorageWrite,
                                          vk::PipelineStageFlagBits2::eComputeShader,
                                          vk::AccessFlagBits2::eShaderSampledRead));
        recordRtReflectionFilter(cmd, frame_index);
        ssr_zeroed_ = false;
        return;
    } else {
        // Lo acumulado por el filtro de los reflejos por rayos se queda viejo.
        if (!isolated()) rt_reflection_history_valid_ = false;
        // Sin frame anterior, con el SSR apagado o en las vistas aisladas (las
        // caras de la sonda), el shader no refleja nada y no hace falta la
        // piramide.
        const bool trace = reflections && ssr_history_ready_ && !isolated();
        // La profundidad minima de este frame, que recorre el rayo.
        if (trace) ssr_pyramids_.recordDepthPyramid(cmd);
        // Va despues de la GI: la historia HDR ya esta como textura.
        pipelineBarrier(cmd, discardToAttachment(*ssr_raw_.handle()));

        GpuSsgiPush push{};
        // La vista-proyeccion, con su jitter, con la que se dibujo la historia.
        push.previous_view_projection = scene_history_view_projection_;
        // w: mips de la historia que valen (el frame anterior pudo guardar
        // solo el nivel 0: reflejos apagados o por rayos).
        push.params = Vec4{trace ? 1.0f : 0.0f, 1.0f, static_cast<float>(ssr_pyramids_.depthLevels()),
                           static_cast<float>(scene_history_mips_ ? ssr_pyramids_.colorLevels() : 1u)};
        drawFullscreen(cmd, ssr_pass_, &ssr_sets_[frame_index], ssr_raw_, &push);
    }

    // --- Filtro espacial (suaviza el borde del reflejo en lo satinado) ---
    pipelineBarrier(cmd, {raw_to_sampled, discardToAttachment(*ssr_image_.handle())});
    GpuSsgiPush resolve{};
    resolve.params = Vec4{reflections && !isolated() ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    drawFullscreen(cmd, ssr_resolve_pass_, &ssr_resolve_sets_[frame_index + eyeSet() * kMaxFramesInFlight],
                   ssr_image_, &resolve);
    // Apagados, las dos pasadas dejan ceros en toda la imagen.
    if (!isolated()) ssr_zeroed_ = !reflections;
}

void VulkanRenderer::recordFilterHistoryCopies(const vk::raii::CommandBuffer& cmd) {
    // La segunda vista del editor y las caras de la sonda no escriben las
    // historias.
    if (isolated()) return;
    // Nadie la va a leer (reflejos y GI de pantalla apagados, sin rayos: el
    // preset Bajo, los moviles): ni se copia. Queda vieja: al volver, el
    // primer frame va sin ella.
    if (!post_.reflections && !post_.global_illumination && !rayTracingWanted()) {
        scene_history_stale_ = true;
        return;
    }
    scene_history_stale_ = false;
    // La imagen HDR de este frame (iluminacion, vidrio, agua, particulas) a la
    // historia con mips que el frame siguiente leen el SSR, la GI y los rayos
    // como "frame anterior", con la vista-proyeccion (y el jitter) de esta
    // camara. Antes leian la propia imagen HDR: la segunda vista del editor la
    // sobrescribia (reflejos y rebotes de la otra camara) y sin escalado
    // temporal ya llevaba la profundidad de campo y el motion blur del frame.
    // (La GI guarda su propia historia en su filtro: recordSsgiPass.) Los
    // mips solo los lee el SSR (con rayos, sus reflejos van por otro lado).
    const bool screen_reflections = post_.reflections && !rayTracingActive() && !pathTraceReplacesLighting();
    ssr_pyramids_.recordColorPyramid(cmd, *scene_color_.handle(), screen_reflections);
    scene_history_mips_ = screen_reflections;
    scene_history_view_projection_ = current_jittered_view_projection_;
}

void VulkanRenderer::recordLightingPass(const vk::raii::CommandBuffer& cmd,
                                        std::uint32_t frame_index, const VulkanImage& target) {
    const vk::Extent2D extent = render_extent_;

    // El SSAO pasa a textura y el destino a destino de color: la imagen HDR
    // la dejo el frame anterior como textura del bloom y la composicion; la
    // de la sonda, como origen de la copia al cubo.
    // (La GI la dejo lista su filtro, en compute; los reflejos por rayos,
    // tambien: ssr_image_ ya es textura.)
    std::vector<vk::ImageMemoryBarrier2> barriers = {writtenToSampled(*ssao_image_.handle())};
    // (Saltado con los reflejos apagados: sigue como textura del frame anterior.)
    if (!ssr_image_from_compute_ && !ssr_skipped_) barriers.push_back(writtenToSampled(*ssr_image_.handle()));
    pipelineBarrier(cmd, barriers);
    pipelineBarrier(cmd, {colorBarrier(*target.handle(), vk::ImageLayout::eUndefined,
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eFragmentShader |
                                           vk::PipelineStageFlagBits2::eBlit,
                                       vk::AccessFlagBits2::eShaderSampledRead |
                                           vk::AccessFlagBits2::eTransferRead,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentWrite)});

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *target.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    // El triangulo cubre toda la pantalla, asi que no hace falta limpiar.
    color_attachment.loadOp = vk::AttachmentLoadOp::eDontCare;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);

    compat::beginRendering(cmd, rendering_info);

    // La ligera en los PC de gama baja (presupuesto) y en el modo compatible
    // (su shader ya lo es).
    // UNLIT: la minima del modo Unlit del juego (lighting_unlit.frag).
    // PSX: la suya (lighting_psx.frag), que junta la luz que trae cada vertice.
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, psxNow()             ? *lighting_pass_.psxPipeline()
                                                       : unlitLightingNow() ? *lighting_pass_.unlitPipeline()
                                                       : mobile_level_ == 0 ? *lighting_pass_.mobilePipeline()
                                                                            : *lighting_pass_.pipeline(liteLighting()));
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                    static_cast<float>(extent.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *lighting_pass_.layout(), 0,
                           *lighting_sets_[frame_index], nullptr);

    if ((debug_skip_ & 4u) == 0) cmd.draw(3, 1, 0, 0);

    compat::endRendering(cmd);
}

void VulkanRenderer::copySceneForTransparency(const vk::raii::CommandBuffer& cmd, bool with_mips) {
    const vk::Extent2D extent = render_extent_;
    const std::uint32_t levels = with_mips ? glass_source_.mips() : 1u;
    vk::ImageMemoryBarrier2 glass_barrier =
        colorBarrier(*glass_source_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                     vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                     vk::AccessFlagBits2::eShaderSampledRead,
                     vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite);
    glass_barrier.subresourceRange.levelCount = levels;
    pipelineBarrier(cmd, {colorBarrier(*scene_color_.handle(),
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::ImageLayout::eTransferSrcOptimal,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentWrite,
                                       vk::PipelineStageFlagBits2::eCopy,
                                       vk::AccessFlagBits2::eTransferRead),
                          glass_barrier});
    vk::ImageCopy region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.dstSubresource = region.srcSubresource;
    region.extent = vk::Extent3D{extent.width, extent.height, 1};
    cmd.copyImage(*scene_color_.handle(), vk::ImageLayout::eTransferSrcOptimal,
                  *glass_source_.handle(), vk::ImageLayout::eTransferDstOptimal, region);

    // La profundidad sigue en solo lectura (la leyo la iluminacion): ahora
    // tambien la lee la prueba de profundidad.
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *gbuffer_.depth().handle();
    depth_barrier.subresourceRange =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};

    pipelineBarrier(cmd, {colorBarrier(*scene_color_.handle(), vk::ImageLayout::eTransferSrcOptimal,
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eCopy,
                                       vk::AccessFlagBits2::eTransferRead,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentRead |
                                           vk::AccessFlagBits2::eColorAttachmentWrite),
                          depth_barrier});
    // (Compute: los reflejos del vidrio por rayos, recordGlassReflections.)
    recordMipChain(cmd, *glass_source_.handle(), extent, levels,
                   vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader);
}

// Agua: sobre la imagen HDR (tras el vidrio), con la copia de lo que hay
// detras para la refraccion y la profundidad de solo lectura.
void VulkanRenderer::recordWaterWet(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (!water_pass_.wetAvailable() || isolated() || drawModeNow() != SceneDrawMode::Lit) return;
    // La profundidad se lee y el color se multiplica encima. Despues todo queda
    // como lo dejo la geometria (recordSsaoPass lo pasa a textura).
    const auto depth_barrier = [&](vk::ImageLayout from, vk::ImageLayout to, vk::PipelineStageFlags2 src_stage,
                                   vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
        vk::ImageMemoryBarrier2 b{};
        b.srcStageMask = src_stage;
        b.srcAccessMask = src_access;
        b.dstStageMask = dst_stage;
        b.dstAccessMask = dst_access;
        b.oldLayout = from;
        b.newLayout = to;
        b.image = *gbuffer_.depth().handle();
        b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
        return b;
    };
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    const auto blend = [&](vk::Image image) {
        return colorBarrier(image, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eColorAttachmentOptimal,
                            Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eColorAttachmentOutput,
                            Access::eColorAttachmentRead | Access::eColorAttachmentWrite);
    };
    pipelineBarrier(cmd, {depth_barrier(compat::depthAttachmentLayout(), compat::depthReadOnlyLayout(), Stage::eLateFragmentTests,
                                        Access::eDepthStencilAttachmentWrite, Stage::eFragmentShader, Access::eShaderSampledRead),
                          blend(*gbuffer_.albedo().handle()), blend(*gbuffer_.normal().handle())});
    const vk::Extent2D extent = gbuffer_.extent();
    std::array<vk::RenderingAttachmentInfo, 2> targets{};
    targets[0].imageView = *gbuffer_.albedo().view();
    targets[1].imageView = *gbuffer_.normal().view();
    for (vk::RenderingAttachmentInfo& target : targets) {
        target.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
        target.loadOp = vk::AttachmentLoadOp::eLoad;
        target.storeOp = vk::AttachmentStoreOp::eStore;
    }
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(targets);
    compat::beginRendering(cmd, rendering_info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                    0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    water_pass_.recordWet(cmd, frame_index, skin_sets_[frame_index], glass_sets_[frame_index]);
    compat::endRendering(cmd);
    pipelineBarrier(cmd, {depth_barrier(compat::depthReadOnlyLayout(), compat::depthAttachmentLayout(), Stage::eFragmentShader,
                                        Access::eShaderSampledRead, Stage::eEarlyFragmentTests | Stage::eLateFragmentTests,
                                        Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite)});
}

void VulkanRenderer::copySceneForWater(const vk::raii::CommandBuffer& cmd, bool with_mips) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    const std::uint32_t levels = with_mips ? glass_source_.mips() : 1u;
    const auto copy = [&](vk::ImageLayout from, vk::ImageLayout to, vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                          vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
        vk::ImageMemoryBarrier2 b = colorBarrier(*glass_source_.handle(), from, to, src_stage, src_access, dst_stage, dst_access);
        b.subresourceRange.levelCount = levels;
        return b;
    };
    const auto readers = Stage::eFragmentShader | Stage::eComputeShader;
    pipelineBarrier(cmd, {colorBarrier(*scene_color_.handle(), vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eColorAttachmentOutput,
                                       Access::eColorAttachmentWrite, Stage::eComputeShader, Access::eShaderSampledRead),
                          copy(vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, readers, Access::eShaderSampledRead,
                               Stage::eComputeShader, Access::eShaderStorageWrite)});
    water_sight_.copyScene(cmd, levels);
    pipelineBarrier(cmd, {colorBarrier(*scene_color_.handle(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                       vk::ImageLayout::eColorAttachmentOptimal, Stage::eComputeShader, Access::eShaderSampledRead,
                                       Stage::eColorAttachmentOutput,
                                       Access::eColorAttachmentRead | Access::eColorAttachmentWrite),
                          copy(vk::ImageLayout::eGeneral, vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eComputeShader,
                               Access::eShaderStorageWrite, readers, Access::eShaderSampledRead)});
}

void VulkanRenderer::recordWaterPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    // Lo que sigue, solo si este cuadro ve agua (WaterSight.h): por eso la copia
    // va en computo y la profundidad, dibujada.
    const bool sighted = water_sighted_;
    if (sighted) water_sight_.begin(cmd);
    // (Con mips donde el agua los lee: setLowQuality.)
    const bool mips = !liteLighting() && !simpleLighting();
    if (sighted) copySceneForWater(cmd, mips);
    else copySceneForTransparency(cmd, mips);
    markDetail(cmd, frame_index, "Agua: copia de la escena");
    const vk::Extent2D extent = render_extent_;

    // El agua se prueba y ESCRIBE en una copia de la profundidad de la escena
    // (las olas se tapan entre si); el shader sigue leyendo la de la escena,
    // sin agua, para el grosor y la refraccion.
    const auto depth_barrier = [](vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                                  vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access,
                                  vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access) {
        vk::ImageMemoryBarrier2 b{};
        b.srcStageMask = src_stage;
        b.srcAccessMask = src_access;
        b.dstStageMask = dst_stage;
        b.dstAccessMask = dst_access;
        b.oldLayout = from;
        b.newLayout = to;
        b.image = image;
        b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
        return b;
    };
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    const Stage tests = Stage::eEarlyFragmentTests;
    if (sighted) {
        pipelineBarrier(cmd, {depth_barrier(*water_depth_.handle(), vk::ImageLayout::eUndefined, compat::depthAttachmentLayout(),
                                            tests | Stage::eLateFragmentTests | Stage::eVertexShader, Access::eDepthStencilAttachmentWrite,
                                            tests | Stage::eLateFragmentTests,
                                            Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite)});
    } else {
    pipelineBarrier(cmd, {depth_barrier(*gbuffer_.depth().handle(), compat::depthReadOnlyLayout(),
                                        vk::ImageLayout::eTransferSrcOptimal,
                                        tests | Stage::eLateFragmentTests | Stage::eFragmentShader | Stage::eComputeShader,
                                        Access::eDepthStencilAttachmentRead | Access::eShaderSampledRead,
                                        Stage::eCopy, Access::eTransferRead),
                          depth_barrier(*water_depth_.handle(), vk::ImageLayout::eUndefined,
                                        vk::ImageLayout::eTransferDstOptimal, tests | Stage::eLateFragmentTests | Stage::eVertexShader,
                                        Access::eDepthStencilAttachmentWrite, Stage::eCopy, Access::eTransferWrite)});
    vk::ImageCopy depth_region{};
    depth_region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eDepth, 0, 0, 1};
    depth_region.dstSubresource = depth_region.srcSubresource;
    depth_region.extent = vk::Extent3D{extent.width, extent.height, 1};
    cmd.copyImage(*gbuffer_.depth().handle(), vk::ImageLayout::eTransferSrcOptimal, *water_depth_.handle(),
                  vk::ImageLayout::eTransferDstOptimal, depth_region);
    pipelineBarrier(cmd, {depth_barrier(*gbuffer_.depth().handle(), vk::ImageLayout::eTransferSrcOptimal,
                                        compat::depthReadOnlyLayout(), Stage::eCopy, Access::eTransferRead,
                                        tests | Stage::eLateFragmentTests | Stage::eFragmentShader | Stage::eComputeShader,
                                        Access::eDepthStencilAttachmentRead | Access::eShaderSampledRead),
                          depth_barrier(*water_depth_.handle(), vk::ImageLayout::eTransferDstOptimal,
                                        compat::depthAttachmentLayout(), Stage::eCopy, Access::eTransferWrite,
                                        tests | Stage::eLateFragmentTests,
                                        Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite)});
    }
    markDetail(cmd, frame_index, "Agua: profundidad");

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *scene_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *water_depth_.view();
    depth_attachment.imageLayout = compat::depthAttachmentLayout();
    depth_attachment.loadOp = sighted ? vk::AttachmentLoadOp::eDontCare : vk::AttachmentLoadOp::eLoad;
    const bool keep_depth = !sighted && precipitation_.drawsSomething();  // la lee la lluvia
    depth_attachment.storeOp = keep_depth ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare;
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    // La segunda salida: su movimiento, sobre el del G-buffer (DLSS, FSR, TAA y el desenfoque lo leen despues).
    std::array<vk::RenderingAttachmentInfo, 2> outputs = {color_attachment, color_attachment};
    outputs[1].imageView = *gbuffer_.velocity().view();
    const bool motion = water_pass_.writesMotion();
    rendering_info.colorAttachmentCount = motion ? 2u : 1u;
    rendering_info.pColorAttachments = outputs.data();
    rendering_info.pDepthAttachment = &depth_attachment;
    if (motion) {
        pipelineBarrier(cmd, {colorBarrier(*gbuffer_.velocity().handle(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::ImageLayout::eColorAttachmentOptimal, Stage::eFragmentShader | Stage::eComputeShader,
                                           Access::eShaderSampledRead, Stage::eColorAttachmentOutput,
                                           Access::eColorAttachmentRead | Access::eColorAttachmentWrite)});
    }

    compat::beginRendering(cmd, rendering_info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                    0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    water_pass_.setViewLayers(view_layers_, voxel_layers_);  // (capas de render, RM2-capas)
    water_pass_.record(cmd, frame_index, skin_sets_[frame_index], glass_sets_[frame_index], sighted);
    compat::endRendering(cmd);
    if (sighted) water_sight_.end(cmd);
    if (keep_depth) {
        pipelineBarrier(cmd, {depth_barrier(*water_depth_.handle(), compat::depthAttachmentLayout(), compat::depthReadOnlyLayout(),
                                            tests | Stage::eLateFragmentTests, Access::eDepthStencilAttachmentWrite,
                                            tests | Stage::eLateFragmentTests | Stage::eVertexShader,
                                            Access::eDepthStencilAttachmentRead | Access::eShaderSampledRead)});
        water_depth_drawn_ = true;
    }
    if (motion) {
        pipelineBarrier(cmd, {colorBarrier(*gbuffer_.velocity().handle(), vk::ImageLayout::eColorAttachmentOptimal,
                                           vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eColorAttachmentOutput,
                                           Access::eColorAttachmentWrite, Stage::eFragmentShader | Stage::eComputeShader,
                                           Access::eShaderSampledRead)});
    }
}

void VulkanRenderer::recordPathTracePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    // Solo la vista principal en Lit: la acumulacion es de una camara.
    if (!pathTracingActive() || isolated() || xr_view_frame_ || drawModeNow() != SceneDrawMode::Lit) {
        return;
    }

    // --- Empezar de nuevo si algo cambio ---
    // Camara (cualquier movimiento), objetos que se mueven o animan, luces,
    // materiales y geometria (los marcan updateUniforms y compania).
    bool camera_moved = false;
    for (int c = 0; c < 4 && !camera_moved; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (std::abs(camera_view_projection_.m[c][r] - path_tracing_view_projection_.m[c][r]) > 1e-6f) {
                camera_moved = true;
                break;
            }
        }
    }
    if (camera_moved || !moved_spheres_.empty() || path_tracing_reset_ || !path_tracing_layout_ready_) {
        path_tracing_samples_ = 0;
        path_tracing_view_projection_ = camera_view_projection_;
        path_tracing_reset_ = false;
    }
    const bool trace = path_tracing_samples_ < path_tracing_max_samples_;

    const vk::Image scene = *scene_color_.handle();
    const vk::Image accumulation = *path_tracing_accumulation_.handle();
    pipelineBarrier(cmd, {colorBarrier(scene, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eGeneral,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentWrite,
                                       vk::PipelineStageFlagBits2::eComputeShader,
                                       vk::AccessFlagBits2::eShaderStorageWrite),
                          colorBarrier(accumulation,
                                       path_tracing_layout_ready_ ? vk::ImageLayout::eGeneral : vk::ImageLayout::eUndefined,
                                       vk::ImageLayout::eGeneral, vk::PipelineStageFlagBits2::eComputeShader,
                                       vk::AccessFlagBits2::eShaderStorageWrite,
                                       vk::PipelineStageFlagBits2::eComputeShader,
                                       vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eShaderStorageWrite)});
    path_tracing_layout_ready_ = true;

    const RayTracing::Push push = pathTracePush(path_tracing_samples_ > 0 ? 1.0f : 0.0f, path_tracing_bounces_, trace);
    ray_tracing_.record(cmd, frame_index, RayTracing::Pass::PathTrace, render_extent_, push);
    if (trace) ++path_tracing_samples_;

    // De vuelta a destino de color: el vidrio, el agua y las particulas se
    // dibujan encima.
    pipelineBarrier(cmd, {colorBarrier(scene, vk::ImageLayout::eGeneral, vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eComputeShader,
                                       vk::AccessFlagBits2::eShaderStorageWrite,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput |
                                           vk::PipelineStageFlagBits2::eTransfer,
                                       vk::AccessFlagBits2::eColorAttachmentRead |
                                           vk::AccessFlagBits2::eColorAttachmentWrite |
                                           vk::AccessFlagBits2::eTransferRead)});
}

// Lo que recibe path_trace_common.glsl. `samples`: 0 = empezar de nuevo, 1 =
// sumar a lo acumulado, -n = en tiempo real con n caminos por pixel.
RayTracing::Push VulkanRenderer::pathTracePush(float samples, std::uint32_t bounces, bool trace) const {
    RayTracing::Push push{};
    // (La matriz no la usa el path tracing: su primer valor lleva el radio del sol.)
    // Las demas columnas, la niebla (path_trace_common.glsl).
    core::Mat4& extra = push.previous_view_projection;
    extra.m[0][0] = path_tracing_sun_angle_ * 0.5f * std::numbers::pi_v<float> / 180.0f;
    const auto column = [&](int i, const Vec4& v) {
        extra.m[i][0] = v.x;
        extra.m[i][1] = v.y;
        extra.m[i][2] = v.z;
        extra.m[i][3] = v.w;
    };
    column(1, Vec4{fog_lights_[0].x, fog_lights_[0].y, fog_lights_[0].z, volumetricActive() ? 1.0f : 0.0f});
    column(2, Vec4{fog_lights_[1].x, fog_lights_[1].y, fog_lights_[1].z, fog_lights_[2].w});
    // (La altura de la base ya va en la columna 2: aqui, cuanto tapa las nubes de arriba.)
    column(3, Vec4{fog_lights_[2].x, fog_lights_[2].y, fog_lights_[2].z, fog_lights_[1].w});
    push.params = Vec4{static_cast<float>(path_tracing_samples_ + frame_count_ * 7919u % 65536u), samples,
                       static_cast<float>(bounces), trace ? 1.0f : 0.0f};
    return push;
}

// El path tracing en tiempo real: un camino por pixel a ssr_image_ (con este
// modo no hay reflejos aparte: los trae el camino) y las guias sin ruido de Ray
// Reconstruction. Va antes de la iluminacion, que le pone el aire
// (tracedSurface); el ruido se quita al escalar (recordVendorUpscale).
void VulkanRenderer::recordPathTraceRealtimePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    rr_guides_this_frame_ = false;
    if (!pathTracingRealtimeNow()) return;
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;

    const std::array<const VulkanImage*, 3> guides = {&rr_diffuse_albedo_, &rr_specular_albedo_, &rr_normal_roughness_};
    std::vector<vk::ImageMemoryBarrier2> barriers;
    for (const VulkanImage* image : guides) {
        barriers.push_back(colorBarrier(*image->handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                                        Stage::eAllCommands, Access::eMemoryRead, Stage::eComputeShader,
                                        Access::eShaderStorageWrite));
    }
    barriers.push_back(colorBarrier(*ssr_image_.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                                    Stage::eAllCommands, Access::eMemoryRead, Stage::eComputeShader,
                                    Access::eShaderStorageWrite));
    if (!path_tracing_layout_ready_) {
        // (La acumulacion de la referencia no se usa, pero el shader la nombra.)
        barriers.push_back(colorBarrier(*path_tracing_accumulation_.handle(), vk::ImageLayout::eUndefined,
                                        vk::ImageLayout::eGeneral, Stage::eTopOfPipe, Access::eNone,
                                        Stage::eComputeShader, Access::eShaderStorageRead));
        path_tracing_layout_ready_ = true;
        path_tracing_reset_ = true;
    }
    pipelineBarrier(cmd, barriers);
    // Todo lo que leen las guias y los rayos (G-buffer, sombra de las nubes)
    // acaba de escribirse y quizas solo se preparo para el fragment shader.
    memoryBarrier(cmd, Stage::eAllCommands, Access::eMemoryWrite, Stage::eComputeShader, Access::eShaderRead);

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *rr_guides_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *rr_guides_pass_.layout(), 0, *rr_guides_sets_[frame_index],
                           nullptr);
    cmd.dispatch((render_extent_.width + 7) / 8, (render_extent_.height + 7) / 8, 1);

    ray_tracing_.record(cmd, frame_index, RayTracing::Pass::PathTrace, render_extent_,
                        pathTracePush(-static_cast<float>(path_tracing_realtime_samples_), path_tracing_realtime_bounces_, true));

    // Si cada camino vio el cielo (el alfa) a gi_image_, a media resolucion:
    // en este modo no hay GI, y sin ese dato el aire de una casa se iluminaba
    // como el de la calle (volumetric_froxels.comp).
    if (volumetricActive()) {
        memoryBarrier(cmd, Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eBlit,
                      Access::eTransferRead | Access::eTransferWrite);
        const auto corner = [](const vk::Extent2D& e) {
            return vk::Offset3D{static_cast<std::int32_t>(e.width), static_cast<std::int32_t>(e.height), 1};
        };
        vk::ImageBlit half{};
        half.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        half.dstSubresource = half.srcSubresource;
        half.srcOffsets[1] = corner(ssr_image_.extent());
        half.dstOffsets[1] = corner(gi_image_.extent());
        cmd.blitImage(*ssr_image_.handle(), vk::ImageLayout::eGeneral, *gi_image_.handle(), vk::ImageLayout::eGeneral, half,
                      vk::Filter::eLinear);
        memoryBarrier(cmd, Stage::eBlit, Access::eTransferWrite, Stage::eComputeShader, Access::eShaderSampledRead);
    }

    barriers.clear();
    for (const VulkanImage* image : guides) {
        barriers.push_back(colorBarrier(*image->handle(), vk::ImageLayout::eGeneral, vk::ImageLayout::eShaderReadOnlyOptimal,
                                        Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eAllCommands,
                                        Access::eMemoryRead));
    }
    barriers.push_back(colorBarrier(*ssr_image_.handle(), vk::ImageLayout::eGeneral, vk::ImageLayout::eShaderReadOnlyOptimal,
                                    Stage::eAllCommands, Access::eMemoryWrite, Stage::eFragmentShader,
                                    Access::eShaderSampledRead));
    pipelineBarrier(cmd, barriers);
    ssr_image_from_compute_ = true;  // recordLightingPass: ya es textura
    rr_guides_this_frame_ = true;
}

void VulkanRenderer::setPathTracingRealtimeEnabled(bool enabled) {
    if (enabled == path_tracing_realtime_) return;
    path_tracing_realtime_ = enabled;
    budget_.reset();  // otro coste: se vuelve a medir
    if (enabled && !pathTracingRealtimeSupported()) {
        std::cout << "[Vulkan] Path tracing en tiempo real: " << pathTracingRealtimeStatus() << "\n";
    }
    if (!initialized_) return;
    applyEffectiveGraphics();  // Ray Reconstruction va en el sitio de DLSS
    if (rayTargetsKey() != rt_targets_key_) targets_dirty_ = true;
    if (shadowMapOutdated()) shadow_map_dirty_ = settings_dirty_ = true;  // (desiredShadowResolution)
}

std::string VulkanRenderer::pathTracingRealtimeStatus() const {
    if (!device_.rayTracingSupported() || device_.compatMode()) return "esta GPU no traza rayos por hardware";
    if (!dlss_.rayReconstructionAvailable()) return "DLSS Ray Reconstruction " + dlss_.rayReconstructionStatus();
    if (!path_tracing_realtime_) return "apagado";
    if (path_tracing_) return "en pausa: manda el path tracing de referencia";
    if (!rr_ready_) return rr_error_.empty() ? "preparandose" : rr_error_;
    if (!ray_tracing_.ready()) return "esperando la escena de rayos";
    return "en marcha";
}

// v3-transparentes: preparar (que vidrio se ve, su orden, la oclusion y la
// copia de la escena) y dibujar van aparte: el orden comun de lo transparente
// (render.TransparentSort) dibuja el vidrio por tramos entre lo demas.
bool VulkanRenderer::prepareGlassDraws(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    // --- Que vidrio se ve ---
    // Pocas submallas (las ventanas): se prueban en la CPU contra el frustum.
    const core::Frustum frustum(camera_view_projection_);
    std::vector<GlassDraw>& visible = glass_draws_;
    visible.clear();
    // Que modelos tienen algo transparente (una vez por modelo y frame, no
    // por objeto): casi ninguno, y asi la mayoria de objetos no se recorren.
    // (glass_models_: updateGlassModels, solo los que cambian.)
    updateGlassModels();
    for (std::size_t m = 0; m < skinned_models_.size() && !glass_rays_wanted_; ++m) {
        if (glass_models_[m] == 0) continue;
        const SkinnedModel& model = skinned_models_[m];
        for (const asset::SubMesh& submesh : model.submeshes()) {
            if (!rayTracedGlass(model.materials()[submesh.material])) continue;
            glass_rays_wanted_ = true;
            break;
        }
    }
    for (std::size_t d = 0; d < actor_draws_.size(); ++d) {
        const DrawLite& lite = draw_lites_[d];
        if ((lite.flags & kLiteShadowsOnly) != 0 || lite.model >= glass_models_.size() ||
            (glass_models_[lite.model] == 0 && (lite.flags & kLiteSmooth) == 0)) {
            continue;
        }
        const ActorDraw& draw = actor_draws_[d];
        if (draw.smooth_fade && !frustum.intersects(core::Aabb{draw.bounds_center - Vec3{draw.bounds_radius, draw.bounds_radius, draw.bounds_radius},
                                                               draw.bounds_center + Vec3{draw.bounds_radius, draw.bounds_radius, draw.bounds_radius}})) {
            continue;
        }
        const SkinnedModel& model = skinned_models_[draw.model];
        const auto& submeshes = model.submeshes();
        for (std::uint32_t i = 0; i < submeshes.size(); ++i) {
            // Fundido suave: tambien sus submallas opacas, mezcladas (sin
            // .crshader opaco: su codigo es del G-buffer).
            const bool fade = draw.smooth_fade && !model.materials()[submeshes[i].material].transparent;
            if (!fade && !model.materials()[submeshes[i].material].transparent) {
                continue;
            }
            if (draw.per_submesh && !frustum.intersects(lod0Box(draw, i))) {
                continue;
            }
            visible.push_back(GlassDraw{&draw, i, fade});
        }
    }
    if (visible.empty()) {
        glass_occlusion_ready_ = false;
        return false;
    }
    // De atras adelante: la mezcla alfa (premultiplicada) y el vidrio sobre
    // vidrio dependen del orden. Por el centro de su caja (o de su esfera).
    if (visible.size() > 1) {
        const Vec3 eye = camera_position_;
        const auto distance2 = [&](const GlassDraw& glass) {
            const ActorDraw& draw = *glass.actor;
            // El arma en primera persona (RM-capas), la ultima: esta delante
            // de todo (su profundidad comprimida), aunque su transform la
            // lleve lejos.
            if (draw.viewmodel) return -1.0f;
            Vec3 center = draw.bounds_center;
            if (draw.per_submesh) {
                const core::Aabb& box = lod0Box(draw, glass.submesh);
                center = (box.min + box.max) * 0.5f;
            }
            const Vec3 d = center - eye;
            return core::dot(d, d);
        };
        std::sort(visible.begin(), visible.end(), [&](const GlassDraw& a, const GlassDraw& b) {
            return distance2(a) > distance2(b);
        });
    }

    // --- Oclusion: la GPU anula las tapadas por lo ya dibujado ---
    // Con la piramide Hi-Z de este frame (solo si el culling en GPU la hizo
    // con esta camara): cada submalla sigue con su llamada y su material, en
    // el mismo orden, pero de un comando indirecto que glass_cull.comp deja
    // en 0 instancias si esta tapada.
    bool glass_indirect = false;
    if (glass_occlusion_ready_) {
        glass_items_.clear();
        for (const GlassDraw& glass : visible) {
            const ActorDraw& draw = *glass.actor;
            const asset::SubMesh& submesh = skinned_models_[draw.model].submeshes()[glass.submesh];
            GpuGlassItem item{};
            core::Aabb box{};
            if (draw.per_submesh) {
                // La de LOD0 (el vidrio se dibuja con LOD0); sin sus cajas
                // (otro LOD en la camara), world_box, que siempre la cubre.
                box = lod0Box(draw, glass.submesh);
            } else {
                const Vec3 r{draw.bounds_radius, draw.bounds_radius, draw.bounds_radius};
                box = core::Aabb{draw.bounds_center - r, draw.bounds_center + r};
            }
            if (draw.viewmodel) {
                // Arma en primera persona (RM-capas): su caja real queda tras
                // las paredes, pero se dibuja delante de todo. Una caja con el
                // ojo dentro nunca se da por tapada (glass_cull.comp).
                box = core::Aabb{camera_position_ - Vec3{0.05f, 0.05f, 0.05f}, camera_position_ + Vec3{0.05f, 0.05f, 0.05f}};
            }
            item.bounds_min = toVec4(box.min, 0.0f);
            item.bounds_max = toVec4(box.max, 0.0f);
            item.first_index = submesh.first_index;
            item.index_count = submesh.index_count;
            glass_items_.push_back(item);
        }
        glass_indirect = gpu_culling_.recordGlassCull(device_, cmd, frame_index, glass_items_, camera_buffers_);
    }

    glass_indirect_ = glass_indirect;
    glass_occlusion_ready_ = false;

    // --- Copia de la imagen sin vidrio: es lo que el vidrio refleja ---
    copySceneForTransparency(cmd, glassRaysNow());
    recordGlassReflections(cmd, frame_index);
    return true;
}

void VulkanRenderer::recordGlassPass(const vk::raii::CommandBuffer& cmd,
                                     std::uint32_t frame_index) {
    if (!prepareGlassDraws(cmd, frame_index)) return;
    const vk::Extent2D extent = render_extent_;

    // --- Dibujo, mezclado sobre la imagen HDR ---
    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *scene_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;

    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *gbuffer_.depth().view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    drawGlassRange(cmd, frame_index, 0, static_cast<std::uint32_t>(glass_draws_.size()));
    compat::endRendering(cmd);
}

// Las submallas [first, first + count) de glass_draws_ (con el renderizado
// abierto sobre la imagen HDR y el depth en solo lectura).
void VulkanRenderer::drawGlassRange(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                    std::uint32_t first, std::uint32_t count, bool surface) {
    const vk::Extent2D extent = render_extent_;
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                    static_cast<float>(extent.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                     surface ? *skinned_pass_.glassSurfacePipeline() : *skinned_pass_.glassPipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.glassLayout(), 0,
                           *skin_sets_[frame_index], nullptr);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.glassLayout(), 2,
                           *glass_sets_[frame_index], nullptr);
    bindTransparentFog(cmd, *skinned_pass_.glassLayout(), 3, frame_index);  // v3-transparentes

    const ActorDraw* bound_actor = nullptr;
    std::uint32_t bound_material = UINT32_MAX;
    // Pipeline enlazada: -1 el vidrio, si no el id del .crshader (domain
    // transparent). Mismo layout: los sets siguen valiendo al cambiar.
    std::int32_t bound_glass_shader = -1;
    const vk::Buffer glass_commands = glass_indirect_ ? *gpu_culling_.glassCommands(frame_index).handle() : vk::Buffer{};
    std::uint32_t glass_slot = first;
    bool viewmodel_viewport = false;
    const std::uint32_t end = std::min(first + count, static_cast<std::uint32_t>(glass_draws_.size()));
    for (std::uint32_t g = first; g < end; ++g) {
        const GlassDraw& glass = glass_draws_[g];
        const ActorDraw& draw = *glass.actor;
        const SkinnedModel& model = skinned_models_[draw.model];
        if (surface && !rayTracedGlass(glass)) {
            ++glass_slot;
            continue;
        }
        if (draw.viewmodel != viewmodel_viewport) {
            // Lo transparente del arma en primera persona (RM-capas), con la
            // misma profundidad comprimida que su parte opaca (no lo tapan
            // las paredes). Van los ultimos (orden de arriba).
            viewmodel_viewport = draw.viewmodel;
            cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                            0.0f, viewmodel_viewport ? viewmodel_depth_range_ : 1.0f});
        }
        if (&draw != bound_actor) {
            bindActorVertices(cmd, frame_index, draw, model);
            cmd.bindIndexBuffer(*model.indices().handle(), 0, vk::IndexType::eUint32);
            bound_actor = &draw;
            bound_material = UINT32_MAX;
        }
        const asset::SubMesh& submesh = model.submeshes()[glass.submesh];
        if (submesh.material != bound_material) {
            const SkinnedModel::Material& material = model.materials()[submesh.material];
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.glassLayout(),
                                   1, *model.materialSet(submesh.material), nullptr);
            // .crshader con domain transparent: su pipeline (surface_forward.frag).
            const std::int32_t shader =
                !glass.fade && surfaceTransparent(material.surface_shader) && !wire_gbuffer_ &&
                        surfacePipeline(material.surface_shader) != vk::Pipeline{}
                    ? material.surface_shader
                    : -1;
            if (shader != bound_glass_shader) {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                                 shader >= 0 ? surfacePipeline(shader) : *skinned_pass_.glassPipeline());
                bound_glass_shader = shader;
            }
            GpuSkinnedPush push{};
            push.model = draw.transform;
            push.base_color = material.base_color;
            push.emissive = material.emissive;
            push.material = material.params;
            push.bone_offset = draw.bone_offset;
            push.reflectance = material.reflectance;
            // Transmision de Disney (glass.frag) o, con un .crshader, su
            // bloque de propiedades.
            push.pick_id = shader >= 0 ? pushSurfaceParams(frame_index, material.surface_params) : material.shading;
            if (glass.fade) {
                // Opaco en fundido suave: mezcla alfa (bits 4-5 = 1) con la
                // opacidad de la instancia (glass.frag, shadeTransparent);
                // modelo estandar, o sin luz si lo era.
                const bool unlit = (material.shading & 0xFu) == static_cast<std::uint32_t>(SkinnedModel::kShadingUnlit);
                push.pick_id = (material.shading & ~0x7Fu) | (1u << SkinnedModel::kBlendShift) |
                               (unlit ? SkinnedModel::kShadingUnlitBit : 0u);
            }
            cmd.pushConstants<GpuSkinnedPush>(
                *skinned_pass_.glassLayout(),
                vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, push);
            bound_material = submesh.material;
        }
        if (glass_indirect_) {
            cmd.drawIndexedIndirect(glass_commands, static_cast<vk::DeviceSize>(glass_slot) * GpuCulling::kCommandSize, 1,
                                    GpuCulling::kCommandSize);
        } else {
            cmd.drawIndexed(submesh.index_count, 1, submesh.first_index, 0, 0);
        }
        ++glass_slot;
    }
    if (viewmodel_viewport) {
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                        0.0f, 1.0f});
    }
}

void VulkanRenderer::recordOutlinePass(const vk::raii::CommandBuffer& cmd,
                                       std::uint32_t frame_index) {
    if (capturing_) {
        return;
    }
    std::vector<const ActorDraw*> selected;
    for (const ActorDraw& draw : actor_draws_) {
        if (std::find(outlined_actors_.begin(), outlined_actors_.end(), draw.scene_actor) !=
            outlined_actors_.end()) {
            selected.push_back(&draw);
        }
    }
    if (selected.empty()) {
        return;
    }

    // --- 1) Mascara: silueta entera (R) y parte visible (G) ---
    // A la resolucion de pantalla (linea fina y nitida); con escalado se
    // prueba contra la profundidad copiada a ese tamano.
    const bool scaled = render_extent_ != outline_mask_.extent();
    if (scaled) recordOutputDepth(cmd);
    const VulkanImage& depth_image = scaled ? output_depth_ : gbuffer_.depth();
    // La profundidad sigue en solo lectura (la leyeron la iluminacion y el
    // vidrio): ahora tambien la prueba de profundidad.
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader |
                                 vk::PipelineStageFlagBits2::eComputeShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *depth_image.handle();
    depth_barrier.subresourceRange =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {discardToAttachment(*outline_mask_.handle()), depth_barrier});

    const vk::Extent2D extent = outline_mask_.extent();
    vk::RenderingAttachmentInfo mask_attachment{};
    mask_attachment.imageView = *outline_mask_.view();
    mask_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    mask_attachment.loadOp = vk::AttachmentLoadOp::eClear;
    mask_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    mask_attachment.clearValue = vk::ClearValue{vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f}};

    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *depth_image.view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(mask_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                    static_cast<float>(extent.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    // Solo las submallas en el campo de vision (seleccionar un escenario
    // entero, p. ej. la ciudad de Bistro, no debe dibujarlo todo dos veces).
    const core::Frustum frustum(camera_view_projection_);
    for (int visible_only = 0; visible_only < 2; ++visible_only) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                         *skinned_pass_.outlineMaskPipeline(visible_only != 0));
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(),
                               0, *skin_sets_[frame_index], nullptr);
        for (const ActorDraw* draw : selected) {
            const SkinnedModel& model = skinned_models_[draw->model];
            bindActorVertices(cmd, frame_index, *draw, model);
            cmd.bindIndexBuffer(*model.indices().handle(), 0, vk::IndexType::eUint32);
            GpuSkinnedPush push{};
            push.model = depthTestTransform(*draw);
            push.bone_offset = draw->bone_offset;
            push.flags = 2u;  // sin jitter: el contorno no tiembla con el TAA
            cmd.pushConstants<GpuSkinnedPush>(*skinned_pass_.geometryLayout(),
                                              skinned_pass_.geometryPushStages(), 0, push);
            // Todas las submallas, opacas y de vidrio.
            const auto& submeshes = model.submeshes();
            for (std::uint32_t i = 0; i < submeshes.size(); ++i) {
                if (draw->per_submesh && !frustum.intersects(lod0Box(*draw, i))) {
                    continue;
                }
                cmd.drawIndexed(submeshes[i].index_count, 1, submeshes[i].first_index, 0, 0);
            }
        }
    }
    compat::endRendering(cmd);

    // --- 2) Contorno sobre la imagen compuesta ---
    pipelineBarrier(cmd, {writtenToSampled(*outline_mask_.handle()),
                          colorBarrier(*ldr_color_.handle(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentRead |
                                           vk::AccessFlagBits2::eColorAttachmentWrite)});
    drawFullscreen<GpuBloomPush>(cmd, outline_pass_, &outline_sets_[0], ldr_color_, nullptr,
                                 /*load=*/true);
    pipelineBarrier(cmd, writtenToSampled(*ldr_color_.handle()));
}

// Contornos de juego (componente Outline, RM-capas). Como el contorno de
// seleccion del editor, pero en cualquier vista sin ayudas (juego exportado,
// vista Juego, Render Textures) y por estilo: la mascara guarda en R el estilo
// (+1) de la silueta entera y en G el de lo que se ve; game_outline.frag
// dibuja el borde (siempre / solo lo tapado / solo lo visible) y el relleno de
// lo tapado. Reutiliza outline_mask_ (cada pasada la borra antes).
void VulkanRenderer::recordGameOutlinePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (capturing_ || game_outlines_.empty() || !outline_mask_.isValid()) return;
    // Estilo (+1) por actor de la escena; 0 = sin contorno.
    std::uint32_t max_actor = 0;
    for (const scene::OutlinedActor& o : game_outlines_.actors) max_actor = std::max(max_actor, o.actor);
    std::vector<std::uint8_t> style_of(static_cast<std::size_t>(max_actor) + 1, 0);
    const auto style_count = static_cast<std::uint32_t>(std::min<std::size_t>(game_outlines_.styles.size(),
                                                                               scene::kMaxOutlineStyles));
    for (const scene::OutlinedActor& o : game_outlines_.actors) {
        style_of[o.actor] = static_cast<std::uint8_t>(std::min(o.style, style_count - 1) + 1);
    }
    std::vector<const ActorDraw*> outlined;
    for (const ActorDraw& draw : actor_draws_) {
        // Lo que esta vista no ve (capas, solo sombras) no lleva contorno. El
        // arma en primera persona si (RM2-capas): se dibuja con su misma
        // profundidad comprimida (abajo).
        if (draw.shadows_only || draw.scene_actor >= style_of.size()) continue;
        if (style_of[draw.scene_actor] != 0) outlined.push_back(&draw);
    }
    if (outlined.empty()) return;

    // --- 1) Mascara: estilo de la silueta (R) y de lo visible (G) ---
    const bool scaled = render_extent_ != outline_mask_.extent();
    if (scaled) recordOutputDepth(cmd);
    const VulkanImage& depth_image = scaled ? output_depth_ : gbuffer_.depth();
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader |
                                 vk::PipelineStageFlagBits2::eComputeShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *depth_image.handle();
    depth_barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {discardToAttachment(*outline_mask_.handle()), depth_barrier});

    const vk::Extent2D extent = outline_mask_.extent();
    vk::RenderingAttachmentInfo mask_attachment{};
    mask_attachment.imageView = *outline_mask_.view();
    mask_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    mask_attachment.loadOp = vk::AttachmentLoadOp::eClear;
    mask_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    mask_attachment.clearValue = vk::ClearValue{vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f}};
    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *depth_image.view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(mask_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                    0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    const core::Frustum frustum(camera_view_projection_);
    for (int visible_only = 0; visible_only < 2; ++visible_only) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *skinned_pass_.gameOutlineMaskPipeline(visible_only != 0));
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(), 0,
                               *skin_sets_[frame_index], nullptr);
        bool viewmodel_viewport = false;
        for (const ActorDraw* draw : outlined) {
            if (draw->viewmodel != viewmodel_viewport) {
                // Arma en primera persona: el rango de profundidad comprimido
                // del G-buffer (drawViewmodelActors), o "lo visible" no casaria.
                viewmodel_viewport = draw->viewmodel;
                cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                                static_cast<float>(extent.height), 0.0f,
                                                viewmodel_viewport ? viewmodel_depth_range_ : 1.0f});
            }
            const SkinnedModel& model = skinned_models_[draw->model];
            bindActorVertices(cmd, frame_index, *draw, model);
            cmd.bindIndexBuffer(*model.indices(draw->lod).handle(), 0, vk::IndexType::eUint32);
            GpuSkinnedPush push{};
            push.model = depthTestTransform(*draw);
            push.bone_offset = draw->bone_offset;
            push.pick_id = style_of[draw->scene_actor];  // estilo + 1
            push.flags = 2u;  // sin jitter: el contorno no tiembla con el TAA
            cmd.pushConstants<GpuSkinnedPush>(*skinned_pass_.geometryLayout(), skinned_pass_.geometryPushStages(), 0,
                                              push);
            // Con el LOD que dibujo el G-buffer (la prueba de lo visible
            // compara con esa profundidad; con LOD0 lo de lejos salia "tapado"
            // a trozos), todas sus submallas, opacas y de vidrio.
            const auto& submeshes = model.lodSubmeshes(draw->lod);
            for (std::uint32_t i = 0; i < submeshes.size(); ++i) {
                if (draw->per_submesh) {
                    if (const core::Aabb* box = submeshBox(*draw, i); box != nullptr && !frustum.intersects(*box)) continue;
                }
                cmd.drawIndexed(submeshes[i].index_count, 1, submeshes[i].first_index, 0, 0);
            }
        }
        if (viewmodel_viewport) {
            cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                            static_cast<float>(extent.height), 0.0f, 1.0f});
        }
    }
    compat::endRendering(cmd);

    // --- 2) Bordes y relleno sobre la imagen compuesta ---
    pipelineBarrier(cmd, {writtenToSampled(*outline_mask_.handle()),
                          colorBarrier(*ldr_color_.handle(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentRead |
                                           vk::AccessFlagBits2::eColorAttachmentWrite)});
    const std::array<std::uint32_t, 32> push = game_outlines_.pack();
    drawFullscreen(cmd, game_outline_pass_, &game_outline_sets_[0], ldr_color_, &push, /*load=*/true);
    pipelineBarrier(cmd, writtenToSampled(*ldr_color_.handle()));
}

std::uint32_t VulkanRenderer::createUiTexture(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height) {
    if (!initialized_ || rgba == nullptr || width == 0 || height == 0) return 0;
    const std::uint32_t id = next_ui_texture_++;
    VulkanTexture& texture = ui_textures_[id];
    texture.create(device_, width, height, rgba);
    return id;
}

std::uint32_t VulkanRenderer::createUiTextureCompressed(const asset::TextureData& texture) {
    // Movil (ASTC/ETC2 de asset::loadMobileImage): no hace falta BC.
    if (initialized_ && mobileTextureVkFormat(device_, texture) != vk::Format::eUndefined) {
        const std::uint32_t id = next_ui_texture_++;
        if (createMobileTexture(ui_textures_[id], device_, texture)) return id;
        ui_textures_.erase(id);
        return 0;
    }
    if (!initialized_ || texture.pixels.empty() || texture.width == 0 || texture.height == 0 ||
        !device_.textureCompressionBcSupported()) {
        return 0;
    }
    vk::Format format = vk::Format::eUndefined;
    std::uint32_t block_bytes = 16;
    switch (texture.format) {
        case asset::TextureFormat::Bc1: format = vk::Format::eBc1RgbaUnormBlock; block_bytes = 8; break;
        case asset::TextureFormat::Bc2: format = vk::Format::eBc2UnormBlock; break;
        case asset::TextureFormat::Bc3: format = vk::Format::eBc3UnormBlock; break;
        case asset::TextureFormat::Bc4: format = vk::Format::eBc4UnormBlock; block_bytes = 8; break;
        case asset::TextureFormat::Bc5: format = vk::Format::eBc5UnormBlock; break;
        case asset::TextureFormat::Bc7: format = vk::Format::eBc7UnormBlock; break;
        case asset::TextureFormat::Rgba8: return 0;
    }
    if (format == vk::Format::eUndefined) return 0;
    const std::uint32_t id = next_ui_texture_++;
    try {
        ui_textures_[id].createCompressed(device_, texture.width, texture.height, format, block_bytes,
                                          std::max(texture.mip_levels, 1u), texture.pixels.data(), texture.pixels.size());
    } catch (const std::exception& e) {
        std::cerr << "[UI] No se pudo subir la imagen comprimida " << texture.name << ": " << e.what() << "\n";
        ui_textures_.erase(id);
        return 0;
    }
    return id;
}

VkImageView VulkanRenderer::uiTextureView(std::uint32_t id) const {
    const auto it = ui_textures_.find(id);
    return it != ui_textures_.end() ? static_cast<VkImageView>(*it->second.view()) : VK_NULL_HANDLE;
}

void VulkanRenderer::destroyUiTextures(const std::vector<std::uint32_t>& ids) {
    if (ids.empty()) return;
    // Algun frame en vuelo puede estar dibujandolas: se retiran por fence
    // (VulkanDevice::retireAfterGpu), sin parar la GPU. Quien tenga sets que
    // las apunten (ImGui) los suelta antes, como siempre.
    std::vector<std::shared_ptr<const void>> retired;
    retired.reserve(ids.size());
    for (const std::uint32_t id : ids) {
        const auto it = ui_textures_.find(id);
        if (it == ui_textures_.end()) continue;
        retired.push_back(VulkanDevice::keepAlive(std::move(it->second)));
        ui_textures_.erase(it);
    }
    device_.retireAfterGpu(std::move(retired));
}

std::uint32_t VulkanRenderer::createTerrain(std::uint32_t resolution, std::uint32_t splat_resolution) {
    if (!initialized_) return 0;
    const std::uint32_t id = terrain_pass_.createTerrain(resolution, splat_resolution);
    cascades_valid_ = false;
    return id;
}

std::uint32_t VulkanRenderer::adoptTerrain(const std::shared_ptr<PreparedTerrain>& prepared) {
    if (!initialized_) return 0;
    const std::uint32_t id = terrain_pass_.adoptTerrain(prepared);
    if (id != 0) cascades_valid_ = false;
    return id;
}

void VulkanRenderer::destroyTerrain(std::uint32_t id) {
    terrain_pass_.destroyTerrain(id);
    cascades_valid_ = false;
}

void VulkanRenderer::updateTerrainHeights(std::uint32_t id, const float* heights, std::uint32_t x, std::uint32_t y,
                                          std::uint32_t w, std::uint32_t h) {
    terrain_pass_.updateHeights(id, heights, x, y, w, h);
    cascades_valid_ = false;  // las sombras cacheadas ya no valen
}

void VulkanRenderer::shiftOrigin(const core::Vec3& offset) {
    world_origin_[0] += offset.x;
    world_origin_[1] += offset.y;
    world_origin_[2] += offset.z;
    voxel_pass_.shiftOrigin(offset);
    probe_position_ = probe_position_ - offset;
    probe_capture_position_ = probe_capture_position_ - offset;
    probe_last_camera_ = probe_last_camera_ - offset;  // (si no, parece que corre)
    probe_lost_swap_position_ = probe_lost_swap_position_ - offset;
    for (core::Vec3& center : probe_centers_) center = center - offset;
    // El mapa de oclusion del cielo esta en las coordenadas viejas: se rehace.
    sky_map_drawn_ = false;
    // Las vista-proyecciones de frames anteriores, a las coordenadas nuevas
    // (los puntos se mueven -offset: p_viejo = p_nuevo + offset). Sin esto,
    // los vectores de movimiento del frame siguiente dan un barrido completo.
    const core::Mat4 to_old = core::translate(offset);
    motion_view_projection_ = motion_view_projection_ * to_old;
    history_view_projection_ = history_view_projection_ * to_old;
    main_jittered_view_projection_ = main_jittered_view_projection_ * to_old;
    history_jittered_view_projection_ = history_jittered_view_projection_ * to_old;
    scene_history_view_projection_ = scene_history_view_projection_ * to_old;
    camera_view_projection_ = camera_view_projection_ * to_old;
    previous_view_projection_ = previous_view_projection_ * to_old;
    hiz_view_projection_ = hiz_view_projection_ * to_old;
    xr_eye1_.motion_view_projection = xr_eye1_.motion_view_projection * to_old;
    // Lo guardado del frame anterior esta en las coordenadas viejas (la
    // exposicion no: mover el origen no es un corte).
    const bool keep_exposure_reset = exposure_reset_pending_;
    const bool keep_clouds = clouds_.historyValid();
    // La del aire si vale: se busca por la vista anterior, que tambien se pasa a
    // las coordenadas nuevas (y el ruido de los bancos va por el origen).
    const bool keep_air_history = air_history_valid_;
    air_previous_view_projection_ = air_previous_view_projection_ * to_old;
    air_previous_camera_ = air_previous_camera_ - offset;
    invalidateHistory();
    exposure_reset_pending_ = keep_exposure_reset;
    // La de las nubes si vale: se reproyecta con la matriz de arriba, y sin
    // ella volverian a empezar (un parpadeo cada kilometro).
    clouds_.shiftOrigin(keep_clouds);
    fire_volumes_.shiftOrigin(-offset);
    air_history_valid_ = keep_air_history;
    cascades_valid_ = false;
    local_shadows_.invalidate();
    rain_map_ready_ = false;
    // Todo en otras coordenadas: nada del registro de los actores vale (el
    // frame que viene los ve a todos como nuevos y lo rehace entero).
    previous_actor_motion_.clear();
    actor_motion_.clear();
    dropPersistentActors();
    ray_tracing_.resetCache();  // sus celdas estan en las coordenadas viejas
}

void VulkanRenderer::invalidateHistory() {
    taa_history_valid_ = false;
    scene_history_valid_ = false;
    ssr_history_ready_ = false;
    gi_filter_history_valid_ = false;
    rt_shadow_history_valid_ = false;
    rt_reflection_history_valid_ = false;
    clouds_.invalidateHistory();
    fire_volumes_.invalidateHistory();
    air_history_valid_ = false;
    xr_eye1_.taa_valid = xr_eye1_.gi_valid = false;  // el otro ojo
    xr_eye1_.rt_shadow_valid = xr_eye1_.rt_reflection_valid = false;
    // Corte de camara, cambio de vista o escena nueva: la exposicion no viene
    // de la vista anterior. (El desplazamiento del origen y el cambio de
    // tamano de los destinos la conservan: ver sus llamadas.)
    exposure_reset_pending_ = true;
}

// El resultado del frame (imagen compuesta con contorno y gizmos) a la imagen
// de la vista activa. Las dos terminan como textura.
void VulkanRenderer::recordViewCopy(const vk::raii::CommandBuffer& cmd) {
    VulkanImage& target = view_images_[view_slot_];
    constexpr vk::ImageLayout kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    pipelineBarrier(cmd, {colorBarrier(*ldr_color_.handle(), kRead, vk::ImageLayout::eTransferSrcOptimal,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput |
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eShaderSampledRead,
                                       vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead),
                          colorBarrier(*target.handle(), kRead, vk::ImageLayout::eTransferDstOptimal,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eCopy,
                                       vk::AccessFlagBits2::eTransferWrite)});
    const vk::Extent2D extent = ldr_color_.extent();
    vk::ImageCopy region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.dstSubresource = region.srcSubresource;
    region.extent = vk::Extent3D{extent.width, extent.height, 1};
    cmd.copyImage(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, *target.handle(),
                  vk::ImageLayout::eTransferDstOptimal, region);
    pipelineBarrier(cmd, {colorBarrier(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, kRead,
                                       vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead),
                          colorBarrier(*target.handle(), vk::ImageLayout::eTransferDstOptimal, kRead,
                                       vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead)});
}

// -----------------------------------------------------------------------------
// Render Textures
// -----------------------------------------------------------------------------

void VulkanRenderer::retireRenderTextureImage(RenderTextureSlot& slot) {
    RetiredRenderTexture retired;
    retired.image = std::move(slot.image);
    retired.ui_view = std::move(slot.ui_view);
    retired.frames_left = kMaxFramesInFlight + 1;
    retired_render_textures_.push_back(std::move(retired));
    slot.image = VulkanImage{};
    slot.ui_view = nullptr;
}

bool VulkanRenderer::renderTextureValid(std::int32_t id) const {
    return id >= 0 && static_cast<std::size_t>(id) < render_textures_.size() && render_textures_[id]->alive;
}

void VulkanRenderer::createRenderTextureImage(RenderTextureSlot& slot, std::uint32_t width, std::uint32_t height) {
    // UNORM con vista sRGB: la composicion ya escribe con gamma (como la
    // pantalla) y la copia no la cambia; al leerla en un material, la vista
    // sRGB la devuelve lineal, como cualquier textura de color.
    slot.image.create(device_, vk::Extent2D{std::clamp(width, 1u, 8192u), std::clamp(height, 1u, 8192u)},
                      vk::Format::eR8G8B8A8Unorm,
                      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                          vk::ImageUsageFlagBits::eTransferSrc,  // readRenderTexture (capturas del MCP)
                      vk::ImageAspectFlagBits::eColor, 1, vk::Format::eR8G8B8A8Srgb);
    vk::ImageViewCreateInfo ui_info{};
    ui_info.image = *slot.image.handle();
    ui_info.viewType = vk::ImageViewType::e2D;
    ui_info.format = vk::Format::eR8G8B8A8Unorm;
    ui_info.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    slot.ui_view = vk::raii::ImageView(device_.handle(), ui_info);
    // Sin esperar (antes submitOneTime: la CPU esperaba a los frames en vuelo
    // de la cola de graficos): los frames que la leen se envian despues a la
    // misma cola, y la imagen la retira retireRenderTextureImage con margen.
    device_.submitAsync([&](const vk::raii::CommandBuffer& cmd) {
        pipelineBarrier(cmd, colorBarrier(*slot.image.handle(), vk::ImageLayout::eUndefined,
                                          vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eTopOfPipe,
                                          vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eClear,
                                          vk::AccessFlagBits2::eTransferWrite));
        const vk::ClearColorValue black(std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f});
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        cmd.clearColorImage(*slot.image.handle(), vk::ImageLayout::eTransferDstOptimal, black, range);
        pipelineBarrier(cmd, colorBarrier(*slot.image.handle(), vk::ImageLayout::eTransferDstOptimal,
                                          vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eClear,
                                          vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                                          vk::AccessFlagBits2::eShaderSampledRead));
    });
    slot.alive = true;
}

std::int32_t VulkanRenderer::createRenderTexture(std::uint32_t width, std::uint32_t height) {
    if (!initialized_ || width == 0 || height == 0) return -1;
    std::int32_t id = -1;
    for (std::size_t i = 0; i < render_textures_.size(); ++i) {
        if (!render_textures_[i]->alive) {
            id = static_cast<std::int32_t>(i);
            break;
        }
    }
    if (id < 0) {
        render_textures_.push_back(std::make_unique<RenderTextureSlot>());
        id = static_cast<std::int32_t>(render_textures_.size() - 1);
    }
    createRenderTextureImage(*render_textures_[id], width, height);
    ++render_texture_generation_;
    rebindRenderTexture(id);  // modelos que ya la esperaban
    return id;
}

void VulkanRenderer::resizeRenderTexture(std::int32_t id, std::uint32_t width, std::uint32_t height) {
    if (!renderTextureValid(id) || width == 0 || height == 0) return;
    const vk::Extent2D current = render_textures_[id]->image.extent();
    if (current.width == std::clamp(width, 1u, 8192u) && current.height == std::clamp(height, 1u, 8192u)) return;
    // La imagen vieja la puede estar leyendo la interfaz de este frame (vista
    // previa, miniatura del material): se retira, no se destruye. Los sets de
    // material que la apuntan son de todos los frames: antes de reescribirlos
    // (rebindRenderTexture, que solo espera si algun modelo la usa) basta con
    // que acaben los frames en vuelo, no toda la GPU (antes, waitIdle aqui:
    // tambien esperaba a las subidas del streaming).
    retireRenderTextureImage(*render_textures_[id]);
    createRenderTextureImage(*render_textures_[id], width, height);
    ++render_texture_generation_;
    rebindRenderTexture(id);
}

void VulkanRenderer::destroyRenderTexture(std::int32_t id) {
    if (!renderTextureValid(id)) return;
    // (Sin waitIdle: la imagen se retira y rebindRenderTexture espera a los
    // frames en vuelo solo si algun material la usa.)
    // Si un video escribia en ella: su pendiente, planos internos y sets fuera
    // (si no, quedarian vivos y el id reutilizado heredaria el hueco).
    video_textures_.forget(id);
    render_textures_[id]->alive = false;
    rebindRenderTexture(id);  // sus materiales vuelven a la textura por defecto
    retireRenderTextureImage(*render_textures_[id]);
    ++render_texture_generation_;
}

vk::Extent2D VulkanRenderer::renderTextureExtent(std::int32_t id) const {
    return renderTextureValid(id) ? render_textures_[id]->image.extent() : vk::Extent2D{0, 0};
}

VkImageView VulkanRenderer::renderTextureView(std::int32_t id) const {
    return renderTextureValid(id) ? static_cast<VkImageView>(*render_textures_[id]->ui_view) : VK_NULL_HANDLE;
}

void VulkanRenderer::bindRenderTextures(std::uint32_t model) {
    if (model >= skinned_models_.size()) return;
    SkinnedModel& m = skinned_models_[model];
    for (const SkinnedModel::RenderTextureRef& ref : m.renderTextureRefs()) {
        const vk::ImageView view = renderTextureValid(ref.texture) ? *render_textures_[ref.texture]->image.view()
                                                                   : vk::ImageView{};
        m.setMaterialImage(device_, skinned_pass_, ref.material, ref.binding, view);
    }
}

void VulkanRenderer::rebindRenderTexture(std::int32_t id) {
    bool waited = false;
    for (std::uint32_t i = 0; i < skinned_models_.size(); ++i) {
        for (const SkinnedModel::RenderTextureRef& ref : skinned_models_[i].renderTextureRefs()) {
            if (ref.texture == id) {
                // Los sets de material son de todos los frames: no se pueden
                // reescribir mientras un frame en vuelo los usa. Una vez y solo
                // si hace falta (una Render Texture de la UI no la usa ningun
                // material): los frames en vuelo, no toda la GPU.
                if (!waited) {
                    waitFramesInFlight();
                    waited = true;
                }
                bindRenderTextures(i);
                break;
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Video (VideoTextures.h): texturas de video en el espacio de ids de las
// Render Textures, subidas dentro del command buffer y planos de camara.
// -----------------------------------------------------------------------------

std::int32_t VulkanRenderer::createVideoTexture(std::uint32_t width, std::uint32_t height) {
    if (!video_textures_.created()) return -1;
    return createRenderTexture(width, height);
}

void VulkanRenderer::destroyVideoTexture(std::int32_t id) {
    if (!renderTextureValid(id)) return;
    video_textures_.forget(id);  // pendiente, planos internos y sets: retirados
    destroyRenderTexture(id);
}

void VulkanRenderer::releaseVideoFrames(std::int32_t id) {
    if (id >= 0) video_textures_.forget(id);
}

bool VulkanRenderer::submitVideoFrame(std::int32_t id, const VideoUpload& upload) {
    if (!initialized_ || !renderTextureValid(id)) return false;
    return video_textures_.submit(id, upload);
}

void VulkanRenderer::setVideoPlane(int plane, std::int32_t id, float alpha, int aspect) {
    video_textures_.setPlane(plane, renderTextureValid(id) ? id : -1, alpha, aspect);
}

VideoTarget VulkanRenderer::videoTarget(std::int32_t id) const {
    VideoTarget target;
    if (!renderTextureValid(id)) return target;
    const RenderTextureSlot& slot = *render_textures_[id];
    if (!slot.image.isValid()) return target;
    target.image = *slot.image.handle();
    target.view = *slot.ui_view;
    target.extent = slot.image.extent();
    return target;
}

void VulkanRenderer::recordVideoUploads(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    video_textures_.recordUploads(device_, cmd, frame_index, [this](std::int32_t id) { return videoTarget(id); });
}

void VulkanRenderer::recordVideoPlanes(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    // La profundidad de la escena a su resolucion (con escalado, la interna):
    // el shader la lee con UV normalizadas, sin copiarla.
    video_textures_.recordPlanes(device_, cmd, frame_index, ldr_color_, gbuffer_.depth(), compat::depthReadOnlyLayout(),
                                 [this](std::int32_t id) { return videoTarget(id); });
}

bool VulkanRenderer::renderToTexture(const scene::Scene& scene, const scene::Camera& camera, std::int32_t id,
                                     bool still) {
    if (!initialized_ || !renderTextureValid(id) || !swapchain_.isValid()) return false;
    const vk::Extent2D extent = render_textures_[id]->image.extent();
    // La camara con la proporcion de la textura: la imagen de la escena (la de
    // la vista) se estira al copiarla y la geometria queda bien.
    scene::Camera view = camera;
    view.setAspectRatio(static_cast<float>(extent.width) / static_cast<float>(std::max(extent.height, 1u)));
    const bool helpers = editor_helpers_;
    editor_helpers_ = false;  // sin contorno, gizmos ni picking
    camera_override_ = &view;
    render_texture_target_ = id;
    const std::uint64_t copies = render_texture_copies_;
    still_view_ = still;
    drawFrame(scene, false);
    still_view_ = false;
    if (far_borrowed_) {
        // Los mapas lejanos se quedaron alrededor de la foto: la vista
        // principal vuelve a dibujar los suyos.
        far_borrowed_ = false;
        far_level_valid_ = {};
        far_animated_on_ = false;
        far_content_next_ = 0;
    }
    const bool drawn = render_texture_copies_ != copies;
    render_texture_target_ = -1;
    camera_override_ = nullptr;
    editor_helpers_ = helpers;

    ++render_texture_draw_count_;
    const auto now = std::chrono::steady_clock::now();
    if (now - render_texture_second_ >= std::chrono::seconds(1)) {
        render_texture_draws_ = render_texture_draw_count_;
        render_texture_draw_count_ = 0;
        render_texture_second_ = now;
    }
    return drawn;
}

bool VulkanRenderer::readRenderTexture(std::int32_t id, asset::ImageRgba8& image) {
    image = asset::ImageRgba8{};
    if (!initialized_ || !renderTextureValid(id)) return false;
    VulkanImage& source = render_textures_[static_cast<std::size_t>(id)]->image;
    device_.waitIdle();  // el frame que la relleno ya termino
    const vk::Extent2D extent = source.extent();
    const vk::DeviceSize size = static_cast<vk::DeviceSize>(extent.width) * extent.height * 4;
    VulkanBuffer staging;
    staging.create(device_, size, vk::BufferUsageFlagBits::eTransferDst,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    // Siempre en lectura de shader (al crearla y tras cada copia).
    constexpr vk::ImageLayout kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        pipelineBarrier(cmd, colorBarrier(*source.handle(), kRead, vk::ImageLayout::eTransferSrcOptimal,
                                          vk::PipelineStageFlagBits2::eAllCommands, vk::AccessFlagBits2::eMemoryWrite,
                                          vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead));
        vk::BufferImageCopy region{};
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.imageExtent = vk::Extent3D{extent.width, extent.height, 1};
        cmd.copyImageToBuffer(*source.handle(), vk::ImageLayout::eTransferSrcOptimal, *staging.handle(), region);
        pipelineBarrier(cmd, colorBarrier(*source.handle(), vk::ImageLayout::eTransferSrcOptimal, kRead,
                                          vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead,
                                          vk::PipelineStageFlagBits2::eFragmentShader,
                                          vk::AccessFlagBits2::eShaderSampledRead));
    });
    const auto* pixels = static_cast<const std::uint8_t*>(staging.mapped());
    if (pixels == nullptr) return false;
    image.width = extent.width;
    image.height = extent.height;
    image.pixels.assign(pixels, pixels + size);  // UNORM con los bytes ya en sRGB
    for (std::size_t i = 3; i < image.pixels.size(); i += 4) image.pixels[i] = 255;
    staging.destroy();
    return true;
}

// -----------------------------------------------------------------------------
// Realidad virtual: cada ojo es un frame sin presentar que se copia a la
// swapchain de OpenXR.
// -----------------------------------------------------------------------------

void VulkanRenderer::createXrStaging() {
    const VkExtent2D e = xr_.eyeExtent();
    // Mismo orden de canales que la swapchain, en UNORM: el blit escala sin
    // tocar la gamma y la copia a la imagen sRGB lleva los bytes tal cual.
    const vk::Format format =
        xr_.swapchainFormat() == VK_FORMAT_B8G8R8A8_SRGB ? vk::Format::eB8G8R8A8Unorm : vk::Format::eR8G8B8A8Unorm;
    for (VulkanImage& image : xr_staging_) {
        image.create(device_, vk::Extent2D{e.width, e.height}, format,
                     vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst, vk::ImageAspectFlagBits::eColor);
    }
}

bool VulkanRenderer::connectXrSession(std::string* error, bool* needs_restart) {
    if (needs_restart != nullptr) *needs_restart = false;
    const auto fail = [&](const std::string& text, bool restart) {
        if (error != nullptr) *error = text;
        if (needs_restart != nullptr) *needs_restart = restart;
        std::cerr << "[VR] " << text << "\n";
        xr_.shutdown();
        return false;
    };
    if (xr_.available()) return true;
    if (!initialized_) return fail("El render aun no esta listo", false);
    const VkInstance instance = static_cast<VkInstance>(*instance_.handle());
    const VkPhysicalDevice gpu = static_cast<VkPhysicalDevice>(*device_.physicalDevice());
    const VkPhysicalDevice xr_gpu = xr_.physicalDevice(instance);
    if (xr_gpu == VK_NULL_HANDLE) {
        return fail(xr_.error().empty() ? std::string("El runtime de VR no dice en que GPU esta el casco") : xr_.error(), false);
    }
    if (xr_gpu != gpu) {
        return fail("El casco esta en otra GPU (no en " + device_.name() + "): hay que abrir de nuevo con el casco conectado.",
                    true);
    }
    // Lo que pide el runtime: activado, o que este PC no tiene (creando
    // Vulkan con el casco tampoco se activaria; se avisa y se sigue igual).
    std::string missing;
    const auto check = [&](const std::vector<std::string>& wanted, const std::vector<std::string>& enabled,
                           const auto& available) {
        for (const std::string& name : wanted) {
            if (std::find(enabled.begin(), enabled.end(), name) != enabled.end() || !available(name)) continue;
            missing += (missing.empty() ? "" : ", ") + name;
        }
    };
    check(xr_.requiredInstanceExtensions(), instance_.enabledExtensions(),
          [&](const std::string& name) { return instance_.extensionAvailable(name); });
    check(xr_.requiredDeviceExtensions(), device_.enabledExtensions(),
          [&](const std::string& name) { return device_.extensionAvailable(name); });
    if (!missing.empty()) {
        return fail("El casco pide extensiones de Vulkan que no se activaron al abrir (" + missing +
                        "): hay que abrir de nuevo con el casco conectado.",
                    true);
    }
    device_.waitIdle();
    if (!xr_.createSession(instance, gpu, static_cast<VkDevice>(*device_.handle()), device_.queueFamilies().graphics, 0)) {
        return fail("No se pudo empezar la sesion de VR: " + xr_.error(), false);
    }
    createXrStaging();
    std::cout << "[VR] Casco conectado: " << xr_.systemName() << " (" << xr_.runtimeName() << ")" << std::endl;
    return true;
}

void VulkanRenderer::stopXr() {
    const bool had_session = xr_.available();
    if (had_session && initialized_) device_.waitIdle();  // nada en vuelo con las imagenes del casco
    xr_.shutdown();
    xr_views_active_ = false;
    last_xr_view_time_ = {};
    if (eye_state_swapped_) swapEyeState();
    if (had_session) std::cout << "[VR] Casco soltado" << std::endl;
}

void VulkanRenderer::renderXrEye(const scene::Scene& scene, const scene::Camera& camera, int eye) {
    if (!initialized_ || eye < 0 || eye > 1) return;
    const VkImage image = xr_.acquireEye(eye);
    if (image == VK_NULL_HANDLE) return;
    const bool helpers = editor_helpers_;
    editor_helpers_ = false;
    camera_override_ = &camera;
    xr_eye_target_ = eye;
    xr_target_image_ = image;
    xr_copied_ = false;
    drawFrame(scene, false);
    xr_eye_target_ = -1;
    xr_target_image_ = VK_NULL_HANDLE;
    camera_override_ = nullptr;
    editor_helpers_ = helpers;
    if (!xr_copied_) clearXrImage(image);  // no se pudo dibujar (ventana minimizada...)
    xr_.releaseEye(eye);
}

// El estado temporal del ojo derecho entra (o sale) de los miembros: las
// pasadas usan taa_history_ & co. sin saber de que ojo son, y los descriptor
// sets del ojo (eyeSet()) apuntan a sus imagenes.
void VulkanRenderer::swapEyeState() {
    std::swap(taa_history_, xr_eye1_.taa_history);
    std::swap(gi_history_, xr_eye1_.gi_history);
    std::swap(gi_moments_history_, xr_eye1_.gi_moments_history);
    std::swap(rt_shadow_history_, xr_eye1_.rt_shadow_history);
    std::swap(rt_shadow_depth_history_, xr_eye1_.rt_shadow_depth_history);
    std::swap(rt_reflection_history_, xr_eye1_.rt_reflection_history);
    std::swap(rt_reflection_moments_history_, xr_eye1_.rt_reflection_moments_history);
    std::swap(taa_history_valid_, xr_eye1_.taa_valid);
    std::swap(gi_filter_history_valid_, xr_eye1_.gi_valid);
    std::swap(rt_shadow_history_valid_, xr_eye1_.rt_shadow_valid);
    std::swap(rt_reflection_history_valid_, xr_eye1_.rt_reflection_valid);
    std::swap(motion_view_projection_, xr_eye1_.motion_view_projection);
    eye_state_swapped_ = !eye_state_swapped_;
}

bool VulkanRenderer::xrEyeStateReady() const {
    return xr_eye1_.taa_history.isValid() && xr_eye1_.gi_history.isValid() &&
           xr_eye1_.gi_moments_history.isValid() && xr_eye1_.rt_shadow_history.isValid() &&
           xr_eye1_.rt_shadow_depth_history.isValid() && xr_eye1_.rt_reflection_history.isValid() &&
           xr_eye1_.rt_reflection_moments_history.isValid();
}

// VR: las historias del ojo derecho (mismos formatos y tamanos que las del
// izquierdo). Sin casco no se crean.
void VulkanRenderer::createXrEyeTargets(vk::Extent2D render, vk::Extent2D output) {
    if (eye_state_swapped_) swapEyeState();
    xr_eye1_.taa_valid = xr_eye1_.gi_valid = false;
    xr_eye1_.rt_shadow_valid = xr_eye1_.rt_reflection_valid = false;
    if ((xr_output_extent_.width == 0 || xr_output_extent_.height == 0) && !stereo_emulation_) {
        xr_eye1_.taa_history.destroy();
        xr_eye1_.gi_history.destroy();
        xr_eye1_.gi_moments_history.destroy();
        xr_eye1_.rt_shadow_history.destroy();
        xr_eye1_.rt_shadow_depth_history.destroy();
        xr_eye1_.rt_reflection_history.destroy();
        xr_eye1_.rt_reflection_moments_history.destroy();
        return;
    }
    const vk::ImageUsageFlags filter_usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                                             vk::ImageUsageFlagBits::eTransferSrc |
                                             vk::ImageUsageFlagBits::eTransferDst;
    const vk::Extent2D half = bloomLevelExtent(render, 0);
    xr_eye1_.gi_history.create(device_, half, kHdrFormat, filter_usage, vk::ImageAspectFlagBits::eColor);
    xr_eye1_.gi_moments_history.create(device_, half, kHdrFormat, filter_usage, vk::ImageAspectFlagBits::eColor);
    // Historias de los filtros del trazado de rayos (como las del izquierdo:
    // 1 x 1 sin trazado).
    const vk::Extent2D rt_extent = rt_shadow_history_.isValid() ? rt_shadow_history_.extent() : vk::Extent2D{1, 1};
    xr_eye1_.rt_shadow_history.create(device_, rt_extent, vk::Format::eR16G16B16A16Uint, filter_usage,
                                      vk::ImageAspectFlagBits::eColor);
    xr_eye1_.rt_shadow_depth_history.create(device_, rt_extent, vk::Format::eR32Sfloat, filter_usage,
                                            vk::ImageAspectFlagBits::eColor);
    xr_eye1_.rt_reflection_history.create(device_, rt_extent, kHdrFormat, filter_usage, vk::ImageAspectFlagBits::eColor);
    xr_eye1_.rt_reflection_moments_history.create(device_, rt_extent, kHdrFormat, filter_usage,
                                                  vk::ImageAspectFlagBits::eColor);
    xr_eye1_.taa_history.create(device_, output, kHdrFormat,
                                vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                                vk::ImageAspectFlagBits::eColor);
    // Como las del ojo izquierdo: las de la GI en General y a cero, la del TAA
    // como textura.
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        std::vector<vk::ImageMemoryBarrier2> barriers;
        for (const VulkanImage* image : {&xr_eye1_.gi_history, &xr_eye1_.gi_moments_history, &xr_eye1_.rt_shadow_history,
                                         &xr_eye1_.rt_shadow_depth_history, &xr_eye1_.rt_reflection_history,
                                         &xr_eye1_.rt_reflection_moments_history}) {
            barriers.push_back(colorBarrier(*image->handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                                            vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                            vk::PipelineStageFlagBits2::eTransfer,
                                            vk::AccessFlagBits2::eTransferWrite));
        }
        barriers.push_back(colorBarrier(*xr_eye1_.taa_history.handle(), vk::ImageLayout::eUndefined,
                                        vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eTopOfPipe,
                                        vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eFragmentShader,
                                        vk::AccessFlagBits2::eShaderSampledRead));
        pipelineBarrier(cmd, barriers);
        for (const VulkanImage* image : {&xr_eye1_.gi_history, &xr_eye1_.gi_moments_history,
                                         &xr_eye1_.rt_shadow_depth_history, &xr_eye1_.rt_reflection_history,
                                         &xr_eye1_.rt_reflection_moments_history}) {
            cmd.clearColorImage(*image->handle(), vk::ImageLayout::eGeneral, vk::ClearColorValue{0.0f, 0.0f, 0.0f, 0.0f},
                                vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
        }
        cmd.clearColorImage(*xr_eye1_.rt_shadow_history.handle(), vk::ImageLayout::eGeneral,
                            vk::ClearColorValue{std::array<std::uint32_t, 4>{0u, 0u, 0u, 0u}},
                            vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1});
    });
}

void VulkanRenderer::renderXrStereo(const scene::Scene& scene, const std::array<scene::Camera, 2>& eyes,
                                    const scene::Camera& center) {
    if (!initialized_) return;
    if (!xrEyeStateReady()) {
        // Las historias del ojo derecho se crean con los destinos al tamano
        // del casco (applyPendingResize, al empezar el frame): hasta entonces,
        // negro (el casco espera cada ojo desde su sitio, no una imagen comun).
        clearXrEye(0);
        clearXrEye(1);
        return;
    }
    renderStereoViews(scene, eyes, center, /*headset=*/true);
}

void VulkanRenderer::setStereoEmulation(bool on) {
    if (on == stereo_emulation_) return;
    stereo_emulation_ = on;
    targets_dirty_ = true;  // las historias del ojo derecho (createXrEyeTargets)
    applyEffectiveGraphics();
}

void VulkanRenderer::renderStereoEmulated(const scene::Scene& scene, const std::array<scene::Camera, 2>& eyes,
                                          const scene::Camera& center) {
    if (!initialized_ || !stereo_emulation_ || !xrEyeStateReady()) return;
    renderStereoViews(scene, eyes, center, /*headset=*/false);
}

// Los dos ojos como vistas principales (con el casco, cada uno a su imagen de
// OpenXR; emulado, sin imagen: la ventana enseña el ultimo).
void VulkanRenderer::renderStereoViews(const scene::Scene& scene, const std::array<scene::Camera, 2>& eyes,
                                       const scene::Camera& center, bool headset) {
    const bool helpers = editor_helpers_;
    editor_helpers_ = false;
    shadow_camera_override_ = &center;
    xr_stereo_view_ = true;
    xr_eye_recorded_ = false;
    for (int eye = 0; eye < 2; ++eye) {
        VkImage image = VK_NULL_HANDLE;
        if (headset) {
            image = xr_.acquireEye(eye);
            if (image == VK_NULL_HANDLE) continue;
        }
        // El segundo ojo usa lo que dibujo el primero (sombras, cielo): si el
        // primero no se pudo dibujar, este tampoco.
        if (eye == 1 && !xr_eye_recorded_) {
            if (headset) {
                clearXrImage(image);
                xr_.releaseEye(eye);
            }
            continue;
        }
        camera_override_ = &eyes[static_cast<std::size_t>(eye)];
        xr_eye_target_ = eye;
        xr_target_image_ = image;
        xr_view_frame_ = true;
        xr_view_eye_ = eye;
        xr_copied_ = false;
        drawFrame(scene, false);
        xr_view_frame_ = false;
        xr_eye_target_ = -1;
        xr_target_image_ = VK_NULL_HANDLE;
        if (headset) {
            if (!xr_copied_) clearXrImage(image);  // no se pudo dibujar
            xr_.releaseEye(eye);
        }
    }
    xr_stereo_view_ = false;
    xr_view_eye_ = 0;
    shadow_camera_override_ = nullptr;
    camera_override_ = nullptr;
    editor_helpers_ = helpers;
    xr_views_active_ = xr_eye_recorded_;  // la ventana enseña el ultimo ojo
}

void VulkanRenderer::renderXrMono(const scene::Scene& scene, const scene::Camera& camera) {
    if (!initialized_) return;
    const VkImage left = xr_.acquireEye(0);
    const VkImage right = xr_.acquireEye(1);
    if (left == VK_NULL_HANDLE || right == VK_NULL_HANDLE) {
        if (left != VK_NULL_HANDLE) xr_.releaseEye(0);
        if (right != VK_NULL_HANDLE) xr_.releaseEye(1);
        return;
    }
    const bool helpers = editor_helpers_;
    editor_helpers_ = false;
    camera_override_ = &camera;
    xr_eye_target_ = 0;
    xr_target_image_ = left;
    xr_mono_second_image_ = right;
    xr_view_frame_ = true;
    xr_copied_ = false;
    drawFrame(scene, false);
    xr_view_frame_ = false;
    xr_views_active_ = true;
    xr_eye_target_ = -1;
    xr_target_image_ = VK_NULL_HANDLE;
    xr_mono_second_image_ = VK_NULL_HANDLE;
    camera_override_ = nullptr;
    editor_helpers_ = helpers;
    if (!xr_copied_) {
        clearXrImage(left);
        clearXrImage(right);
    }
    xr_.releaseEye(0);
    xr_.releaseEye(1);
}

void VulkanRenderer::clearXrEye(int eye) {
    if (!initialized_ || eye < 0 || eye > 1) return;
    const VkImage image = xr_.acquireEye(eye);
    if (image == VK_NULL_HANDLE) return;
    clearXrImage(image);
    xr_.releaseEye(eye);
}

// Negro (un ojo sin camara, o un frame que no se pudo dibujar).
void VulkanRenderer::clearXrImage(VkImage image) {
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        const vk::Image target(image);
        pipelineBarrier(cmd, colorBarrier(target, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eTransferDstOptimal,
                                          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                          vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eClear,
                                          vk::AccessFlagBits2::eTransferWrite));
        const vk::ClearColorValue black(std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f});
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        cmd.clearColorImage(target, vk::ImageLayout::eTransferDstOptimal, black, range);
        pipelineBarrier(cmd, colorBarrier(target, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eColorAttachmentOptimal,
                                          vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite,
                                          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                          vk::AccessFlagBits2::eColorAttachmentWrite));
    });
}

void VulkanRenderer::recordXrEyeCopy(const vk::raii::CommandBuffer& cmd) {
    VulkanImage& staging = xr_staging_[static_cast<std::size_t>(xr_eye_target_)];
    if (xr_target_image_ == VK_NULL_HANDLE || !*staging.handle()) return;
    const vk::Image target(xr_target_image_);
    constexpr vk::ImageLayout kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    // Resultado (8 bits con gamma) -> intermedia del tamano del ojo.
    pipelineBarrier(cmd, {colorBarrier(*ldr_color_.handle(), kRead, vk::ImageLayout::eTransferSrcOptimal,
                                       Stage::eColorAttachmentOutput | Stage::eFragmentShader,
                                       Access::eColorAttachmentWrite | Access::eShaderSampledRead, Stage::eBlit,
                                       Access::eTransferRead),
                          colorBarrier(*staging.handle(), vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                                       Stage::eAllTransfer, Access::eTransferRead, Stage::eBlit, Access::eTransferWrite)});
    const vk::Extent2D from = ldr_color_.extent();
    const vk::Extent2D to = staging.extent();
    vk::ImageBlit region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.dstSubresource = region.srcSubresource;
    region.srcOffsets[1] = vk::Offset3D{static_cast<std::int32_t>(from.width), static_cast<std::int32_t>(from.height), 1};
    region.dstOffsets[1] = vk::Offset3D{static_cast<std::int32_t>(to.width), static_cast<std::int32_t>(to.height), 1};
    cmd.blitImage(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, *staging.handle(),
                  vk::ImageLayout::eTransferDstOptimal, region, vk::Filter::eLinear);
    // Intermedia -> imagen del casco (sRGB): los mismos bytes.
    pipelineBarrier(cmd, {colorBarrier(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, kRead, Stage::eBlit,
                                       Access::eTransferRead, Stage::eFragmentShader, Access::eShaderSampledRead),
                          colorBarrier(*staging.handle(), vk::ImageLayout::eTransferDstOptimal,
                                       vk::ImageLayout::eTransferSrcOptimal, Stage::eBlit, Access::eTransferWrite,
                                       Stage::eCopy, Access::eTransferRead),
                          colorBarrier(target, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eTransferDstOptimal,
                                       Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eCopy,
                                       Access::eTransferWrite)});
    vk::ImageCopy copy{};
    copy.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    copy.dstSubresource = copy.srcSubresource;
    copy.extent = vk::Extent3D{to.width, to.height, 1};
    cmd.copyImage(*staging.handle(), vk::ImageLayout::eTransferSrcOptimal, target, vk::ImageLayout::eTransferDstOptimal, copy);
    // El runtime la espera en COLOR_ATTACHMENT_OPTIMAL.
    pipelineBarrier(cmd, colorBarrier(target, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eColorAttachmentOptimal,
                                      Stage::eCopy, Access::eTransferWrite, Stage::eColorAttachmentOutput,
                                      Access::eColorAttachmentWrite));
    // Una camara: la misma imagen al otro ojo.
    if (xr_mono_second_image_ != VK_NULL_HANDLE) {
        const vk::Image second(xr_mono_second_image_);
        pipelineBarrier(cmd, colorBarrier(second, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eTransferDstOptimal,
                                          Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eCopy,
                                          Access::eTransferWrite));
        cmd.copyImage(*staging.handle(), vk::ImageLayout::eTransferSrcOptimal, second, vk::ImageLayout::eTransferDstOptimal,
                      copy);
        pipelineBarrier(cmd, colorBarrier(second, vk::ImageLayout::eTransferDstOptimal,
                                          vk::ImageLayout::eColorAttachmentOptimal, Stage::eCopy, Access::eTransferWrite,
                                          Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite));
    }
    xr_copied_ = true;
}

// El resultado (compuesto, con tonemapping) a la textura, escalado.
void VulkanRenderer::recordRenderTextureCopy(const vk::raii::CommandBuffer& cmd) {
    ++render_texture_copies_;
    VulkanImage& target = render_textures_[render_texture_target_]->image;
    constexpr vk::ImageLayout kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    pipelineBarrier(cmd, {colorBarrier(*ldr_color_.handle(), kRead, vk::ImageLayout::eTransferSrcOptimal,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput |
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eShaderSampledRead,
                                       vk::PipelineStageFlagBits2::eBlit, vk::AccessFlagBits2::eTransferRead),
                          colorBarrier(*target.handle(), kRead, vk::ImageLayout::eTransferDstOptimal,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eBlit,
                                       vk::AccessFlagBits2::eTransferWrite)});
    const vk::Extent2D from = ldr_color_.extent();
    const vk::Extent2D to = target.extent();
    vk::ImageBlit region{};
    region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.dstSubresource = region.srcSubresource;
    region.srcOffsets[1] = vk::Offset3D{static_cast<std::int32_t>(from.width), static_cast<std::int32_t>(from.height), 1};
    region.dstOffsets[1] = vk::Offset3D{static_cast<std::int32_t>(to.width), static_cast<std::int32_t>(to.height), 1};
    cmd.blitImage(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, *target.handle(),
                  vk::ImageLayout::eTransferDstOptimal, region, vk::Filter::eLinear);
    pipelineBarrier(cmd, {colorBarrier(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, kRead,
                                       vk::PipelineStageFlagBits2::eBlit, vk::AccessFlagBits2::eTransferRead,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead),
                          colorBarrier(*target.handle(), vk::ImageLayout::eTransferDstOptimal, kRead,
                                       vk::PipelineStageFlagBits2::eBlit, vk::AccessFlagBits2::eTransferWrite,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead)});
}

void VulkanRenderer::requestPick(std::uint32_t x, std::uint32_t y) {
    // Llegan en pixeles de pantalla; el picking se dibuja a la resolucion interna.
    const vk::Extent2D output = ldr_color_.extent();
    if (output.width > 0 && output.height > 0 && render_extent_.width > 0) {
        x = static_cast<std::uint32_t>(static_cast<std::uint64_t>(x) * render_extent_.width / output.width);
        y = static_cast<std::uint32_t>(static_cast<std::uint64_t>(y) * render_extent_.height / output.height);
    }
    pick_requested_ = true;
    pick_request_ = PickResult{};
    pick_request_.x = x;
    pick_request_.y = y;
    pick_result_.reset();
}

void VulkanRenderer::updateModelMaterial(std::uint32_t model, std::uint32_t material,
                                         const asset::MaterialData& data) {
    if (model >= skinned_models_.size() || material >= skinned_models_[model].materials().size()) {
        return;
    }
    SkinnedModel::Material& gpu = skinned_models_[model].materials()[material];
    path_tracing_reset_ = true;  // el material cambia lo que se ve
    if (model_material_revision_.size() <= model) model_material_revision_.resize(model + 1, 0u);
    ++model_material_revision_[model];  // (la lista conservada rehace sus objetos)
    // Lo que cambia la silueta en los mapas de sombra (relieve teselado, su
    // altura, el alfa del recorte): las sombras guardadas ya no valen. Solo
    // si cambia de verdad (el Inspector puede mandarlo cada frame).
    const std::uint32_t shadow_flags_before = gpu.shader_flags;
    const float height_before = gpu.emissive.w;
    const float alpha_before = gpu.base_color.w;
    gpu.base_color = data.base_color;
    // Con el factor de alfa bajo 0.5 todo se recorta: la sombra va por el
    // pipeline con recorte (skinned_shadow.frag, textura x factor).
    gpu.alpha_masked = gpu.texture_alpha || gpu.base_color.w < 0.5f;
    // opaque_albedo (SkinnedModel::create) no cambia aqui: depende de la
    // textura del color base y de su Render Texture, que no se tocan en vivo;
    // el factor base_color.w lo mira aparte bindMaterialPipeline (>= 0.999).
    // El relieve del parallax solo si el material ya tiene mapa de alturas
    // (ponerlo o quitarlo rehace el modelo).
    const bool relief = (gpu.shader_flags & (GpuSkinnedPush::kFlagHeightMap | GpuSkinnedPush::kFlagTessellation)) != 0;
    gpu.emissive = core::Vec4{data.emissive.x, data.emissive.y, data.emissive.z,
                              relief ? std::max(data.height_scale, 0.0f) : 0.0f};
    // Parallax o teselado, auto-sombra y densidad: se cambian en vivo.
    gpu.shader_flags = SkinnedModel::reliefFlags(gpu.shader_flags, data, relief, skinned_pass_.tessellationEnabled());
    gpu.shading = SkinnedModel::shadingBits(data);
    gpu.params = core::Vec4{data.metallic, data.roughness, data.occlusion_strength,
                            data.normal_map_directx ? -data.normal_scale : data.normal_scale};
    gpu.reflectance = data.reflectance;
    gpu.surface_shader = data.surface_shader;
    gpu.surface_params = data.surface_params;
    // (El detalle de cerca no cambia la silueta.)
    if (((gpu.shader_flags ^ shadow_flags_before) & ~GpuSkinnedPush::kCloseDetailMask) != 0 ||
        gpu.emissive.w != height_before || gpu.base_color.w != alpha_before) {
        staticGeometryChanged();
    }
    // La escena de rayos (reflejos, GI, path tracing): su copia del material
    // (color, metal/rugosidad, emision, tiling), en el siguiente frame. Si
    // cambio el recorte por alfa (otra geometria de la BLAS), entra otra vez
    // (como los modelos editados).
    if (ray_tracing_.sceneBuilt() && !ray_tracing_.updateMaterial(model, material, skinned_models_[model])) {
        rtModelChanged(model);
    }
}

std::int32_t VulkanRenderer::createSurfaceShader(const std::vector<std::uint32_t>& vertex_spirv,
                                                 const std::vector<std::uint32_t>& fragment_spirv,
                                                 std::string* error) {
    return createSurfaceShader(vertex_spirv, fragment_spirv, {}, false, error);
}

bool VulkanRenderer::updateSurfaceShader(std::int32_t id, const std::vector<std::uint32_t>& vertex_spirv,
                                         const std::vector<std::uint32_t>& fragment_spirv, std::string* error) {
    return updateSurfaceShader(id, vertex_spirv, fragment_spirv, {}, false, error);
}

std::int32_t VulkanRenderer::createSurfaceShader(const std::vector<std::uint32_t>& vertex_spirv,
                                                 const std::vector<std::uint32_t>& fragment_spirv,
                                                 const std::vector<std::uint32_t>& shadow_vertex_spirv,
                                                 bool transparent, std::string* error, SurfacePipelines* made) {
    // Modo compatible (moviles, GPU antiguas): sin shaders de superficie del
    // usuario (su set de material no tiene sus texturas); el material se ve
    // con el shader estandar.
    if (device_.compatMode()) {
        if (error) *error = "los shaders de superficie propios no estan en el modo compatible";
        return -1;
    }
    try {
        SurfacePipelines own;
        if (made == nullptr || !*made->main) {
            own = makeSurfacePipelines(device_, skinned_pass_, {vertex_spirv, fragment_spirv, shadow_vertex_spirv, transparent});
            made = &own;
        }
        surface_pipelines_.push_back(std::move(made->main));
        surface_transparent_.push_back(transparent ? 1 : 0);
        surface_shadow_pipelines_.push_back(std::move(made->shadows));
        PsxSurface& psx_surface = psx_surfaces_.emplace_back();
        psx_surface.vertex = vertex_spirv;
        psx_surface.fragment = fragment_spirv;
        psx_surface.transparent = transparent;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return -1;
    }
    if (!shadow_vertex_spirv.empty()) staticGeometryChanged();  // las sombras guardadas ya no valen
    return static_cast<std::int32_t>(surface_pipelines_.size()) - 1;
}

bool VulkanRenderer::updateSurfaceShader(std::int32_t id, const std::vector<std::uint32_t>& vertex_spirv,
                                         const std::vector<std::uint32_t>& fragment_spirv,
                                         const std::vector<std::uint32_t>& shadow_vertex_spirv, bool transparent,
                                         std::string* error, SurfacePipelines* made) {
    if (id < 0 || static_cast<std::size_t>(id) >= surface_pipelines_.size()) {
        if (error) *error = "shader de superficie desconocido";
        return false;
    }
    try {
        SurfacePipelines own;
        if (made == nullptr || !*made->main) {
            own = makeSurfacePipelines(device_, skinned_pass_, {vertex_spirv, fragment_spirv, shadow_vertex_spirv, transparent});
            made = &own;
        }
        // Las anteriores pueden estar en un frame en vuelo: se retiran por
        // fence (antes, waitIdle al guardar un .crshader o al terminar uno
        // compilado en segundo plano).
        const std::size_t index = static_cast<std::size_t>(id);
        vk::raii::Pipeline& slot = surface_pipelines_[index];
        if (*slot) device_.retireAfterGpu({VulkanDevice::keepAlive(std::move(slot))});
        slot = std::move(made->main);
        const bool had_shadow = *surface_shadow_pipelines_[index][0] != vk::Pipeline{};  // (en 32 bits el handle no pasa a bool)
        for (std::size_t s = 0; s < 2; ++s) {
            vk::raii::Pipeline& old_shadow = surface_shadow_pipelines_[index][s];
            if (*old_shadow) device_.retireAfterGpu({VulkanDevice::keepAlive(std::move(old_shadow))});
            old_shadow = std::move(made->shadows[s]);
        }
        surface_transparent_[index] = transparent ? 1 : 0;
        PsxSurface& psx_surface = psx_surfaces_[index];
        if (*psx_surface.pipeline) device_.retireAfterGpu({VulkanDevice::keepAlive(std::move(psx_surface.pipeline))});
        psx_surface = PsxSurface{vertex_spirv, fragment_spirv, transparent, false, nullptr};
        // La silueta en los mapas de sombra cambia (otro vertex(), o ya no lo hay).
        if (had_shadow || !shadow_vertex_spirv.empty()) staticGeometryChanged();
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
    return true;
}

void VulkanRenderer::nameSurfaceShader(std::int32_t id, const std::string& name) {
    if (!device_.debugLabelsEnabled() || id < 0 || static_cast<std::size_t>(id) >= surface_pipelines_.size()) return;
    const auto index = static_cast<std::size_t>(id);
    const std::string base = "crshader " + name;
    device_.setObjectName(*surface_pipelines_[index],
                          (base + (surface_transparent_[index] != 0 ? " (transparente)" : " (G-buffer)")).c_str());
    // [0] la del sol (cascadas), [1] la de las luces locales.
    device_.setObjectName(*surface_shadow_pipelines_[index][0], (base + " (sombra)").c_str());
    device_.setObjectName(*surface_shadow_pipelines_[index][1], (base + " (sombra local)").c_str());
}

std::uint32_t VulkanRenderer::pushSurfaceParams(std::uint32_t frame_index, const std::array<core::Vec4, asset::kSurfaceParamCount>& params) {
    if (frame_index >= surface_param_buffers_.size()) return 0;
    const std::lock_guard<std::mutex> lock(surface_param_mutex_);  // (los tramos graban a la vez)
    std::uint32_t& used = surface_param_used_[frame_index];
    // Lleno (mas de 2048 materiales con shader propio en un frame): se
    // reutiliza el ultimo bloque.
    const std::uint32_t block = std::min(used, kMaxSurfaceParamBlocks - 1);
    if (used < kMaxSurfaceParamBlocks) ++used;
    surface_param_buffers_[frame_index].write(params.data(), sizeof(core::Vec4) * params.size(),
                                              sizeof(core::Vec4) * SkinnedPass::kSurfaceParamCount * block);
    return block;
}

void VulkanRenderer::bindMaterialPipeline(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                          const SkinnedModel::Material& material, std::int32_t& bound_shader,
                                          GpuSkinnedPush& push, bool dissolve) {
    std::int32_t shader = material.surface_shader;
    const vk::Pipeline surface_pipeline = surfacePipeline(shader);
    if (shader >= 0 && surface_pipeline == vk::Pipeline{}) {
        shader = -1;  // sin pipeline (fallo al compilar): el estandar
    }
    // Uno de domain transparent es de la pasada del vidrio (otro layout y otro
    // destino): en el G-buffer, el estandar. Pasa el frame en que un .crshader
    // cambia de dominio, antes de que sus materiales se rehagan.
    if (surfaceTransparent(shader)) shader = -1;
    // En lineas (Wireframe y la pasada de lineas) todos con la estandar.
    if (wire_gbuffer_ || mesh_pipeline_override_ != nullptr) shader = -1;
    // Relieve teselado: solo con el shader estandar y dibujando relleno.
    constexpr std::int32_t kTessellated = -2;
    const bool tessellated = shader < 0 && !wire_gbuffer_ && mesh_pipeline_override_ == nullptr &&
                             tessellatedMaterial(material);
    // Opaco con el shader estandar: la pipeline sin discard (early-Z).
    constexpr std::int32_t kOpaque = -3;
    const bool opaque = shader < 0 && !tessellated && !wire_gbuffer_ && mesh_pipeline_override_ == nullptr &&
                        material.opaque_albedo && material.base_color.w >= 0.999f && !dissolve;
    const std::int32_t key = tessellated ? kTessellated : opaque ? kOpaque : shader;
    if (key != bound_shader) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                         tessellated   ? *skinned_pass_.geometryTessPipeline()
                         : opaque      ? (mobile_level_ == 0 ? *skinned_pass_.geometryOpaqueLitePipeline()
                                                             : *skinned_pass_.geometryOpaquePipeline())
                         : shader >= 0 ? surface_pipeline
                                       : *meshGeometryPipeline());
        bound_shader = key;
    }
    // En la geometria pick_id no se usa: dice el bloque de propiedades.
    if (shader >= 0) push.pick_id = pushSurfaceParams(frame_index, material.surface_params);
}

std::optional<VulkanRenderer::PickResult> VulkanRenderer::takePickResult() {
    std::optional<PickResult> result = pick_result_;
    pick_result_.reset();
    return result;
}

bool VulkanRenderer::pickPending() const {
    if (pick_requested_) return true;
    for (bool in_flight : pick_in_flight_) {
        if (in_flight) return true;
    }
    return false;
}

void VulkanRenderer::recordPickPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    pick_requested_ = false;
    const vk::Extent2D extent = pick_ids_.extent();
    if (pick_request_.x >= extent.width || pick_request_.y >= extent.height || pick_buffers_.empty()) {
        pick_result_ = pick_request_;  // fuera de la imagen: nada
        return;
    }
    const vk::Offset2D pixel{static_cast<std::int32_t>(pick_request_.x), static_cast<std::int32_t>(pick_request_.y)};
    const vk::Rect2D area{pixel, vk::Extent2D{1, 1}};

    // Rayo del pixel (en el mundo) para no mandar a la GPU lo que no puede
    // estar debajo: solo los actores y submallas cuya caja toca el rayo.
    const core::Mat4 inverse = core::inverse(camera_view_projection_);
    const float nx = (static_cast<float>(pick_request_.x) + 0.5f) / static_cast<float>(extent.width) * 2.0f - 1.0f;
    const float ny = (static_cast<float>(pick_request_.y) + 0.5f) / static_cast<float>(extent.height) * 2.0f - 1.0f;
    const core::Vec4 near_h = inverse * core::Vec4{nx, ny, 0.0f, 1.0f};
    const core::Vec4 far_h = inverse * core::Vec4{nx, ny, 1.0f, 1.0f};
    const core::Vec3 origin{near_h.x / near_h.w, near_h.y / near_h.w, near_h.z / near_h.w};
    const core::Vec3 far_point{far_h.x / far_h.w, far_h.y / far_h.w, far_h.z / far_h.w};
    const core::Vec3 direction = core::normalize(far_point - origin);
    const auto hits_sphere = [&](const core::Vec3& center, float radius) {
        const core::Vec3 to_center = center - origin;
        const float along = core::dot(to_center, direction);
        const core::Vec3 closest = origin + direction * std::max(along, 0.0f);
        const core::Vec3 d = center - closest;
        return core::dot(d, d) <= radius * radius;
    };
    const auto hits_box = [&](const core::Aabb& box) {
        float t_min = 0.0f;
        float t_max = 1e30f;
        const float o[3] = {origin.x, origin.y, origin.z};
        const float dir[3] = {direction.x, direction.y, direction.z};
        const float lo[3] = {box.min.x, box.min.y, box.min.z};
        const float hi[3] = {box.max.x, box.max.y, box.max.z};
        for (int i = 0; i < 3; ++i) {
            if (std::abs(dir[i]) < 1e-9f) {
                if (o[i] < lo[i] || o[i] > hi[i]) return false;
                continue;
            }
            float t0 = (lo[i] - o[i]) / dir[i];
            float t1 = (hi[i] - o[i]) / dir[i];
            if (t0 > t1) std::swap(t0, t1);
            t_min = std::max(t_min, t0);
            t_max = std::min(t_max, t1);
            if (t_min > t_max) return false;
        }
        return true;
    };

    // Imagen de IDs como destino (solo se limpia y dibuja el pixel); el
    // depth del G-buffer en solo lectura, como el contorno.
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader |
                                 vk::PipelineStageFlagBits2::eComputeShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *gbuffer_.depth().handle();
    depth_barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {colorBarrier(*pick_ids_.handle(), vk::ImageLayout::eUndefined,
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentWrite),
                          depth_barrier});

    vk::RenderingAttachmentInfo id_attachment{};
    id_attachment.imageView = *pick_ids_.view();
    id_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    id_attachment.loadOp = vk::AttachmentLoadOp::eClear;
    id_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    id_attachment.clearValue = vk::ClearValue{vk::ClearColorValue{std::array<std::uint32_t, 4>{0, 0, 0, 0}}};

    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *gbuffer_.depth().view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = area;
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(id_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                    0.0f, 1.0f});
    cmd.setScissor(0, area);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *skinned_pass_.pickPipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *skinned_pass_.geometryLayout(), 0,
                           *skin_sets_[frame_index], nullptr);
    for (const ActorDraw& draw : actor_draws_) {
        if (draw.shadows_only || !hits_sphere(draw.bounds_center, draw.bounds_radius * 1.01f + 1e-3f)) continue;
        const SkinnedModel& model = skinned_models_[draw.model];
        bindActorVertices(cmd, frame_index, draw, model);
        cmd.bindIndexBuffer(*model.indices().handle(), 0, vk::IndexType::eUint32);
        GpuSkinnedPush push{};
        push.model = depthTestTransform(draw);
        push.bone_offset = draw.bone_offset;
        push.pick_id = draw.scene_actor + 1;
        cmd.pushConstants<GpuSkinnedPush>(*skinned_pass_.geometryLayout(), skinned_pass_.geometryPushStages(), 0,
                                          push);
        const auto& submeshes = model.submeshes();
        std::uint32_t pushed_material = UINT32_MAX;
        for (std::uint32_t i = 0; i < submeshes.size(); ++i) {
            if (draw.per_submesh && !hits_box(lod0Box(draw, i))) continue;
            if (submeshes[i].material != pushed_material) {
                // Tambien el hueco de material: soltar un material en la escena
                // lo pone en la parte que hay bajo el raton.
                pushed_material = submeshes[i].material;
                const std::uint32_t id = (draw.scene_actor + 1) | (std::min(pushed_material, 4095u) << 20);
                cmd.pushConstants<std::uint32_t>(*skinned_pass_.geometryLayout(), skinned_pass_.geometryPushStages(),
                                                 offsetof(GpuSkinnedPush, pick_id), id);
            }
            cmd.drawIndexed(submeshes[i].index_count, 1, submeshes[i].first_index, 0, 0);
        }
    }
    compat::endRendering(cmd);

    // El pixel al buffer que lee la CPU cuando la GPU termine este frame.
    pipelineBarrier(cmd, colorBarrier(*pick_ids_.handle(), vk::ImageLayout::eColorAttachmentOptimal,
                                      vk::ImageLayout::eTransferSrcOptimal,
                                      vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                      vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eTransfer,
                                      vk::AccessFlagBits2::eTransferRead));
    vk::BufferImageCopy region{};
    region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.imageOffset = vk::Offset3D{pixel.x, pixel.y, 0};
    region.imageExtent = vk::Extent3D{1, 1, 1};
    cmd.copyImageToBuffer(*pick_ids_.handle(), vk::ImageLayout::eTransferSrcOptimal,
                          *pick_buffers_[frame_index].handle(), region);
    vk::MemoryBarrier2 to_host{};
    to_host.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
    to_host.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
    to_host.dstStageMask = vk::PipelineStageFlagBits2::eHost;
    to_host.dstAccessMask = vk::AccessFlagBits2::eHostRead;
    vk::DependencyInfo dependency{};
    dependency.setMemoryBarriers(to_host);
    compat::pipelineBarrier(cmd, dependency);

    pick_requests_[frame_index] = pick_request_;
    pick_in_flight_[frame_index] = true;
}

// Buffer de distorsion de las particulas: se borra y se suman los
// desplazamientos de las de distorsion (ParticlePass::recordDistortion); la
// composicion lo lee siempre. Sin particulas de distorsion ni nada de antes
// que borrar, no se graba nada. Tambien los efectos del VFX Graph con mezcla
// Distorsion (VfxPass::recordDistortion; `vfx_draw`: se grabo su pase).
void VulkanRenderer::recordDistortionPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                          bool draw, bool vfx_draw) {
    if (!distortion_.isValid()) return;
    const bool particles = draw && particle_pass_.distortionVertices(frame_index) > 0;
    const bool vfx = vfx_draw && vfx_pass_.hasDistortion(frame_index);
    const bool trails = weapon_trails_drawn_ && weapon_trail_pass_.hasDistortion(frame_index);
    const bool has = particles || vfx || trails;
    if (!has && !distortion_dirty_) return;
    const vk::Extent2D extent = distortion_.extent();
    // Lo anterior no importa (se borra); espera a la lectura de la composicion.
    pipelineBarrier(cmd, discardToAttachment(*distortion_.handle()));

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *distortion_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eClear;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    color_attachment.clearValue = vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}}};

    // Con particulas: el depth de la escena en solo lectura (lo opaco de
    // delante las tapa). recordParticlePass ya lo dejo sincronizado.
    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *gbuffer_.depth().view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    if (has) rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    if (particles) particle_pass_.recordDistortion(cmd, frame_index, extent);
    if (vfx) vfx_pass_.recordDistortion(cmd, frame_index, extent);
    if (trails) {
        weapon_trail_pass_.record(cmd, frame_index, extent, current_jittered_view_projection_, precipitation_light_, 0.0f, true);
    }
    compat::endRendering(cmd);
    pipelineBarrier(cmd, writtenToSampled(*distortion_.handle()));
    distortion_dirty_ = has;
}

const ParticleDrawList& VulkanRenderer::visibleParticles(ParticleDrawList& scratch) const {
    // Capas de render (RM2-capas): sin las que la culling mask de esta vista
    // no ve (una copia solo si hay alguna que quitar).
    scratch = ParticleDrawList{};
    const bool alpha = scene::filterByLayers(particles_.alpha, particles_.alpha_layers, view_layers_, scratch.alpha);
    const bool additive =
        scene::filterByLayers(particles_.additive, particles_.additive_layers, view_layers_, scratch.additive);
    const bool distortion =
        scene::filterByLayers(particles_.distortion, particles_.distortion_layers, view_layers_, scratch.distortion);
    if (!alpha && !additive && !distortion) return particles_;
    if (!alpha) scratch.alpha = particles_.alpha;
    if (!additive) scratch.additive = particles_.additive;
    if (!distortion) scratch.distortion = particles_.distortion;
    return scratch;
}

void VulkanRenderer::recordParticlePass(const vk::raii::CommandBuffer& cmd,
                                        std::uint32_t frame_index) {
    const vk::Extent2D extent = scene_color_.extent();
    // Con el jitter del TAA, como lo opaco (jittered_projection_), y solo las
    // de las capas que ve esta vista.
    ParticleDrawList filtered;
    if (!particle_pass_.prepare(device_, frame_index, visibleParticles(filtered), camera_view_,
                                current_jittered_view_projection_)) {
        return;
    }

    // La imagen HDR sigue como destino de color (iluminacion y vidrio): solo
    // hay que ordenar las escrituras. El depth, en solo lectura.
    vk::ImageMemoryBarrier2 color_barrier = colorBarrier(
        *scene_color_.handle(), vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *gbuffer_.depth().handle();
    depth_barrier.subresourceRange =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {color_barrier, depth_barrier});

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *scene_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;

    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *gbuffer_.depth().view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    particle_pass_.record(cmd, frame_index, extent);
    compat::endRendering(cmd);
}

// Sistema de ambiente: lluvia, nieve, polvo, salpicaduras y el trazo de los
// rayos sobre la imagen HDR (como las particulas: depth en solo lectura, que
// ademas leen las salpicaduras para ponerse sobre el suelo).
void VulkanRenderer::recordPrecipitationPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const vk::Extent2D extent = scene_color_.extent();
    PrecipitationFrame view;
    // Con el jitter del TAA, como lo opaco y su depth (jittered_projection_).
    view.view_projection = current_jittered_view_projection_;
    view.inverse_view_projection = core::inverse(current_jittered_view_projection_);
    view.rain_view_projection = rain_view_projection_;
    view.camera_position = camera_position_;
    view.camera_right = core::normalize(Vec3{camera_view_.m[0][0], camera_view_.m[1][0], camera_view_.m[2][0]});
    view.tan_half_fov = std::abs(camera_projection_.m[1][1]) > 1e-6f ? 1.0f / std::abs(camera_projection_.m[1][1]) : 0.7f;
    view.extent = extent;
    view.rain_map_height = rain_map_ready_ ? rain_map_height_ : 0.0f;
    // Debajo de la superficie no llueve (con olas, a ras, un margen; la propia superficie tapa lo demas).
    view.water_level = water_pass_.surfaceAround();
    if (camera_position_.y > view.water_level) view.water_level -= 0.25f;
    else if (camera_position_.y < view.water_level - 0.35f) view.water_level = 1.0e9f;  // bien dentro: nada (las olas suben y bajan)
    view.light = precipitation_light_;
    view.lamps = precipitation_lamps_;
    view.delta_seconds = isolated() ? 0.0f : frame_delta_seconds_;
    // Con agua en la imagen, contra la profundidad que la incluye: ninguna gota se ve al
    // otro lado de la superficie y las que caen en ella salpican alli, no en el fondo.
    const VulkanImage& depth = water_depth_drawn_ ? water_depth_ : gbuffer_.depth();
    if (!precipitation_pass_.prepare(device_, frame_index, precipitation_, view, rain_map_, *rain_sampler_, depth)) {
        return;
    }

    vk::ImageMemoryBarrier2 color_barrier = colorBarrier(
        *scene_color_.handle(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests | vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests | vk::PipelineStageFlagBits2::eVertexShader;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eShaderSampledRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *depth.handle();
    depth_barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {color_barrier, depth_barrier});

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *scene_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *depth.view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;
    compat::beginRendering(cmd, rendering_info);
    precipitation_pass_.record(cmd, frame_index, extent);
    compat::endRendering(cmd);
}

// Estelas de las armas (componente WeaponTrail): como las particulas, con el depth en solo lectura.
void VulkanRenderer::recordWeaponTrailPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const vk::Extent2D extent = scene_color_.extent();
    if (!isolated()) weapon_trail_seconds_ = std::fmod(weapon_trail_seconds_ + frame_delta_seconds_, 600.0f);
    weapon_trail_pass_.prepare(device_, frame_index, weapon_trails_);

    vk::ImageMemoryBarrier2 color_barrier = colorBarrier(
        *scene_color_.handle(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests | vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *gbuffer_.depth().handle();
    depth_barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {color_barrier, depth_barrier});

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *scene_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *gbuffer_.depth().view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;
    compat::beginRendering(cmd, rendering_info);
    weapon_trail_pass_.record(cmd, frame_index, extent, current_jittered_view_projection_, precipitation_light_,
                              weapon_trail_seconds_, false);
    compat::endRendering(cmd);
}

// Fuego y humo volumetricos (FirePass): sobre la imagen HDR, leyendo el depth
// de la escena como textura (sin adjuntarlo).
void VulkanRenderer::recordFirePass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const vk::Extent2D extent = scene_color_.extent();
    vk::ImageMemoryBarrier2 color_barrier = colorBarrier(
        *scene_color_.handle(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eColorAttachmentOptimal,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::AccessFlagBits2::eColorAttachmentWrite,
        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests | vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *gbuffer_.depth().handle();
    depth_barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {color_barrier, depth_barrier});

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *scene_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    compat::beginRendering(cmd, rendering_info);
    fire_pass_.record(cmd, frame_index, extent, *camera_buffers_[frame_index].handle(), sizeof(GpuCamera),
                      *gbuffer_.depth().view(), fire_lighting_, weather_time_, static_cast<std::uint32_t>(frame_count_));
    compat::endRendering(cmd);
}

// Lit + Wireframe: las lineas de las mallas encima de la imagen iluminada,
// con el depth de la escena (solo lectura): lo tapado no se ve.
void VulkanRenderer::recordWireOverlayPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const vk::Extent2D extent = scene_color_.extent();
    vk::ImageMemoryBarrier2 color_barrier = colorBarrier(
        *scene_color_.handle(), vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite);
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *gbuffer_.depth().handle();
    depth_barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {color_barrier, depth_barrier});

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *scene_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *gbuffer_.depth().view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height),
                                    0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    mesh_pipeline_override_ = &skinned_pass_.wireOverlayPipeline();
    drawCpuActors(cmd, frame_index);
    drawGpuClusters(cmd, frame_index, 0);
    drawGpuClusters(cmd, frame_index, 1);
    mesh_pipeline_override_ = nullptr;
    compat::endRendering(cmd);
}

// Con escalado: la profundidad de la escena copiada (sin filtrar) a la
// resolucion de pantalla, para el contorno y los gizmos. Una vez por frame.
void VulkanRenderer::recordOutputDepth(const vk::raii::CommandBuffer& cmd) {
    if (output_depth_ready_) return;
    output_depth_ready_ = true;
    const vk::Extent2D extent = output_depth_.extent();
    const vk::ImageSubresourceRange depth_range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    vk::ImageMemoryBarrier2 source{};
    source.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests | vk::PipelineStageFlagBits2::eFragmentShader |
                          vk::PipelineStageFlagBits2::eComputeShader;
    source.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    source.dstStageMask = vk::PipelineStageFlagBits2::eTransfer;
    source.dstAccessMask = vk::AccessFlagBits2::eTransferRead;
    source.oldLayout = compat::depthReadOnlyLayout();
    source.newLayout = vk::ImageLayout::eTransferSrcOptimal;
    source.image = *gbuffer_.depth().handle();
    source.subresourceRange = depth_range;
    vk::ImageMemoryBarrier2 target{};
    target.srcStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
    target.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    target.dstStageMask = vk::PipelineStageFlagBits2::eTransfer;
    target.dstAccessMask = vk::AccessFlagBits2::eTransferWrite;
    target.oldLayout = vk::ImageLayout::eUndefined;
    target.newLayout = vk::ImageLayout::eTransferDstOptimal;
    target.image = *output_depth_.handle();
    target.subresourceRange = depth_range;
    pipelineBarrier(cmd, {source, target});
    if (output_depth_blit_) {
        vk::ImageBlit blit{};
        blit.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eDepth, 0, 0, 1};
        blit.dstSubresource = blit.srcSubresource;
        blit.srcOffsets[1] = vk::Offset3D{static_cast<std::int32_t>(render_extent_.width),
                                          static_cast<std::int32_t>(render_extent_.height), 1};
        blit.dstOffsets[1] = vk::Offset3D{static_cast<std::int32_t>(extent.width),
                                          static_cast<std::int32_t>(extent.height), 1};
        cmd.blitImage(*gbuffer_.depth().handle(), vk::ImageLayout::eTransferSrcOptimal, *output_depth_.handle(),
                      vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eNearest);
    } else {
        // Sin blit de profundidad: los gizmos se ven por encima de todo.
        cmd.clearDepthStencilImage(*output_depth_.handle(), vk::ImageLayout::eTransferDstOptimal,
                                   vk::ClearDepthStencilValue{1.0f, 0}, depth_range);
    }
    source.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
    source.srcAccessMask = vk::AccessFlagBits2::eTransferRead;
    source.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eEarlyFragmentTests;
    source.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead | vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    source.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
    source.newLayout = compat::depthReadOnlyLayout();
    target.srcStageMask = vk::PipelineStageFlagBits2::eTransfer;
    target.srcAccessMask = vk::AccessFlagBits2::eTransferWrite;
    target.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
    target.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    target.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    target.newLayout = compat::depthReadOnlyLayout();
    pipelineBarrier(cmd, {source, target});
}

void VulkanRenderer::recordOverlayPass(const vk::raii::CommandBuffer& cmd,
                                       std::uint32_t frame_index) {
    const vk::Extent2D extent = ldr_color_.extent();
    // Los gizmos del editor (vista de Escena) y el dibujo de depuracion de los
    // scripts (Debug.draw*, tambien en la de Juego y en el juego), cada uno con
    // su pase (OverlayPass y buffers propios): la depuracion conserva su grosor
    // y su ocultacion (lo tapado no se ve) aunque haya gizmos, y va encima de
    // ellos salvo del gizmo de transformar (su parte "top", lo ultimo). Los
    // dos en el mismo renderizado (mismas barreras).
    const bool helpers = editor_helpers_ && !overlay_geometry_.empty() &&
                         overlay_pass_.prepare(device_, frame_index, overlay_geometry_, camera_view_projection_, extent);
    const bool debug = !debug_geometry_.empty() && render_texture_target_ < 0 &&
                       debug_overlay_pass_.prepare(device_, frame_index, debug_geometry_, camera_view_projection_, extent);
    if (!helpers && !debug) {
        return;
    }

    // Con escalado, el depth de la escena es de la resolucion interna: se
    // copia escalado (sin filtrar) a uno de la de pantalla para probarlo.
    const bool scaled = render_extent_ != extent;
    const VulkanImage& depth_image = scaled ? output_depth_ : gbuffer_.depth();
    if (scaled) recordOutputDepth(cmd);

    // La imagen compuesta vuelve a ser destino de color; el depth de la
    // escena se prueba en solo lectura (como el contorno).
    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader |
                                 vk::PipelineStageFlagBits2::eComputeShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *depth_image.handle();
    depth_barrier.subresourceRange =
        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {colorBarrier(*ldr_color_.handle(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentRead |
                                           vk::AccessFlagBits2::eColorAttachmentWrite),
                          depth_barrier});

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *ldr_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;

    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *depth_image.view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    if (helpers) {
        overlay_pass_.record(cmd, frame_index, extent, overlay_geometry_,
                             debug ? OverlayPass::Parts::Tested : OverlayPass::Parts::All);
    }
    if (debug) debug_overlay_pass_.record(cmd, frame_index, extent, debug_geometry_);
    if (helpers && debug) overlay_pass_.record(cmd, frame_index, extent, overlay_geometry_, OverlayPass::Parts::Top);
    compat::endRendering(cmd);
    pipelineBarrier(cmd, writtenToSampled(*ldr_color_.handle()));
}

// Paneles de la UI en el mundo sobre la imagen final, con la profundidad de
// la escena (como los gizmos, pero de esta vista: tambien en el juego y en VR).
void VulkanRenderer::recordWorldUiPass(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    (void)frame_index;
    const vk::Extent2D extent = ldr_color_.extent();
    const bool scaled = render_extent_ != extent;
    const VulkanImage& depth_image = scaled ? output_depth_ : gbuffer_.depth();
    if (scaled) recordOutputDepth(cmd);

    vk::ImageMemoryBarrier2 depth_barrier{};
    depth_barrier.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests |
                                 vk::PipelineStageFlagBits2::eFragmentShader |
                                 vk::PipelineStageFlagBits2::eComputeShader;
    depth_barrier.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    depth_barrier.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    depth_barrier.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead;
    depth_barrier.oldLayout = compat::depthReadOnlyLayout();
    depth_barrier.newLayout = compat::depthReadOnlyLayout();
    depth_barrier.image = *depth_image.handle();
    depth_barrier.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    pipelineBarrier(cmd, {colorBarrier(*ldr_color_.handle(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                       vk::ImageLayout::eColorAttachmentOptimal,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead,
                                       vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                       vk::AccessFlagBits2::eColorAttachmentRead |
                                           vk::AccessFlagBits2::eColorAttachmentWrite),
                          depth_barrier});

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *ldr_color_.view();
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;

    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *depth_image.view();
    depth_attachment.imageLayout = compat::depthReadOnlyLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eLoad;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eNone;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);
    rendering_info.pDepthAttachment = &depth_attachment;

    compat::beginRendering(cmd, rendering_info);
    world_ui_pass_.recordQuads(cmd, camera_view_projection_, extent);
    compat::endRendering(cmd);
    pipelineBarrier(cmd, writtenToSampled(*ldr_color_.handle()));
}

// Escalado de la imagen HDR interna a la de pantalla, antes del bloom y la
// composicion: TAA/TAAU (temporal, con historia) o FSR 1 (EASU, espacial), y
// despues la nitidez (RCAS) a upscaled_color_, que es lo que lee el resto.
// -----------------------------------------------------------------------------
// FSR 3.1 y DLSS 4 (TemporalUpscalers.h)
// -----------------------------------------------------------------------------

bool VulkanRenderer::fsr3Supported() const { return !device_.compatMode() && Fsr3Upscaler::supported(); }

Upscaler VulkanRenderer::activeUpscaler() const {
    if (!upscaling_) return Upscaler::Off;
    if ((graphics_.upscaler == Upscaler::Fsr3 || graphics_.upscaler == Upscaler::Dlss) && !vendor_upscaler_) {
        return Upscaler::Taa;
    }
    return graphics_.upscaler;
}

// Tras crear los destinos (el dispositivo esta parado): el contexto del SDK
// elegido con la resolucion interna y la de pantalla. Si no se puede, TAA.
// Crear un contexto cuesta decenas o cientos de ms (FSR 3 compila sus
// pipelines): antes se rehacia cada vez que el presupuesto adaptativo movia la
// resolucion interna, y el tiron hacia bajar otro paso (mas lag que sin
// escalador). Ahora los dos admiten resolucion dinamica: FSR 3 se crea con
// la resolucion de pantalla como maxima y DLSS con la del modo del usuario
// (y un subrectangulo por frame); solo se rehacen con otra pantalla u otro modo.
void VulkanRenderer::configureVendorUpscaler() {
    const vk::Extent2D output = outputExtent();
    const bool same_output = vendor_output_.width == output.width && vendor_output_.height == output.height;
    std::string error;
    if (graphics_.upscaler != Upscaler::Dlss) dlss_.releaseFeature();
    if (graphics_.upscaler != Upscaler::Fsr3) fsr3_.destroy();
    vendor_upscaler_ = false;
    vendor_failed_frames_ = 0;
    vendor_reset_pending_ = false;  // (la historia se tira igual: taa_history_valid_ al final)
    rr_ready_ = false;
    rr_error_.clear();
    dlss_awaited_ = graphics_.upscaler == Upscaler::Dlss && dlss_.starting();
    if (dlss_awaited_) {
        upscaler_status_ = "DLSS arrancando: mientras, TAA";
        vendor_output_ = output;
        taa_history_valid_ = false;
        xr_eye1_.taa_valid = false;
        return;
    }
    if (pathTracingRealtimeWanted() && graphics_.upscaler == Upscaler::Dlss) {
        // Path tracing en tiempo real: Ray Reconstruction en vez de DLSS (que
        // se suelta: son 150-270 MB de video cada una).
        const UpscaleQuality mode =
            DlssUpscaler::modeFor(graphics_.quality, static_cast<float>(render_extent_.width) /
                                                         static_cast<float>(std::max(output.width, 1u)));
        if (!dlss_.rayReconstructionFits(render_extent_.width, render_extent_.height, output.width, output.height, mode)) {
            dlss_.releaseFeature();
            const auto start = std::chrono::steady_clock::now();
            bool created = false;
            device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
                created = dlss_.createRayReconstruction(static_cast<VkCommandBuffer>(*cmd), render_extent_.width,
                                                        render_extent_.height, output.width, output.height, mode, error);
            });
            if (created) {
                std::cout << "[DLSS] Ray Reconstruction creada en "
                          << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
                          << " ms\n";
            } else {
                rr_error_ = error;
                std::cerr << "[DLSS] " << error << ": sin path tracing en tiempo real\n";
                error.clear();
            }
        }
        rr_ready_ = dlss_.rayReconstructionFits(render_extent_.width, render_extent_.height, output.width, output.height,
                                                mode);
        if (rr_ready_) {
            vendor_upscaler_ = true;
            upscaler_status_ = std::string("NVIDIA DLSS Ray Reconstruction ") + DlssUpscaler::modeName(mode) +
                               " (path tracing en tiempo real)";
            vendor_output_ = output;
            taa_history_valid_ = false;
            xr_eye1_.taa_valid = false;
            return;
        }
    } else {
        dlss_.releaseRayReconstruction();
    }
    if (device_.compatMode() && (graphics_.upscaler == Upscaler::Fsr3 || graphics_.upscaler == Upscaler::Dlss)) {
        // Modo compatible (moviles, GPU antiguas): ni FSR 3 ni DLSS.
        upscaler_status_ = "FSR 3 y DLSS no estan en el modo compatible: se usa TAA";
        vendor_output_ = output;
        taa_history_valid_ = false;
        xr_eye1_.taa_valid = false;
        return;
    }
    if (graphics_.upscaler == Upscaler::Fsr3) {
        if (!fsr3_.ready() || !same_output) {
            if (!fsr3_.create(static_cast<VkInstance>(*instance_.handle()), static_cast<VkDevice>(*device_.handle()),
                              static_cast<VkPhysicalDevice>(*device_.physicalDevice()), output.width, output.height,
                              output.width, output.height, error)) {
                upscaler_status_ = "FSR 3 no disponible (" + error + "): se usa TAA";
                std::cerr << "[FSR 3] " << upscaler_status_ << "\n";
            }
        }
        vendor_upscaler_ = fsr3_.ready();
        if (vendor_upscaler_) upscaler_status_ = "AMD FSR 3.1 (INESTABLE)";
    } else if (graphics_.upscaler == Upscaler::Dlss) {
        if (!dlss_.available()) {
            upscaler_status_ = "DLSS no disponible en esta GPU: se usa TAA";
        } else {
            // El modo y la resolucion maxima salen de lo que eligio el usuario;
            // lo que baje el presupuesto va como subrectangulo si el modo lo
            // admite (su rango dinamico en NGX). Antes no se miraba: con DLAA
            // (Nativa, la del juego con Render Resolution 100 %) el presupuesto
            // bajaba la interna al 87 % y NGX rechazaba cada frame
            // (0xBAD00005): no se escribia la salida y la pantalla iba a negro.
            const float scale = renderScale(user_graphics_);
            const vk::Extent2D base{
                std::max(render_extent_.width,
                         static_cast<std::uint32_t>(std::lround(static_cast<float>(output.width) * scale))),
                std::max(render_extent_.height,
                         static_cast<std::uint32_t>(std::lround(static_cast<float>(output.height) * scale)))};
            const bool fits = dlss_.fits(render_extent_.width, render_extent_.height);
            const bool same_mode = dlss_quality_ == user_graphics_.quality &&
                                   (user_graphics_.quality != UpscaleQuality::Custom ||
                                    (dlss_render_.width == base.width && dlss_render_.height == base.height));
            if (!dlss_.featureReady() || !same_output || !fits || !same_mode) {
                // El modo del usuario si admite la interna de ahora; si no (el
                // presupuesto la bajo), el que la admita (p. ej. Calidad en vez
                // de DLAA al 87 %). Se rehace solo cuando sale del rango.
                const float ratio = static_cast<float>(base.width) / static_cast<float>(std::max(output.width, 1u));
                UpscaleQuality mode = UpscaleQuality::Native;
                vk::Extent2D size = base;
                const bool exact = !dlss_.chooseMode(user_graphics_.quality, ratio, output.width, output.height,
                                                     render_extent_.width, render_extent_.height, mode);
                if (exact) {
                    // Ningun modo la admite como subrectangulo (Personalizada
                    // entre el 34 y el 49 %, o NGX sin rangos): la feature va a
                    // su medida, que NGX evalua siempre, y se rehace si cambia.
                    size = render_extent_;
                    if (size.width != base.width || size.height != base.height) {
                        mode = DlssUpscaler::modeFor(UpscaleQuality::Custom,
                                                     static_cast<float>(size.width) /
                                                         static_cast<float>(std::max(output.width, 1u)));
                    }
                }
                bool created = false;
                const auto start = std::chrono::steady_clock::now();
                device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
                    created = dlss_.createFeature(static_cast<VkCommandBuffer>(*cmd), size.width, size.height,
                                                  output.width, output.height, mode, 1.0f, exact, error);
                });
                if (created) {
                    std::cout << "[DLSS] Feature creada en "
                              << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
                              << " ms\n";
                }
                dlss_render_ = created ? base : vk::Extent2D{};
                dlss_quality_ = user_graphics_.quality;
                if (!created) {
                    upscaler_status_ = "DLSS no se pudo crear (" + error + "): se usa TAA";
                    std::cerr << "[DLSS] " << upscaler_status_ << "\n";
                }
            }
            vendor_upscaler_ = dlss_.featureReady() && dlss_.fits(render_extent_.width, render_extent_.height);
            if (vendor_upscaler_) {
                upscaler_status_ = dlss_.featureMode() == UpscaleQuality::Native
                                       ? "NVIDIA DLAA (DLSS 4, INESTABLE)"
                                       : std::string("NVIDIA DLSS 4 ") + DlssUpscaler::modeName(dlss_.featureMode()) +
                                             " (INESTABLE)";
            } else if (dlss_.featureReady()) {
                upscaler_status_ = "DLSS no admite la resolucion interna " + std::to_string(render_extent_.width) + "x" +
                                   std::to_string(render_extent_.height) + ": se usa TAA";
            }
        }
    } else {
        upscaler_status_ = xr_forced_taa_ ? "VR (un ojo por camara): TAA del motor con historia por ojo" : "";
    }
    vendor_output_ = output;
    taa_history_valid_ = false;
    xr_eye1_.taa_valid = false;
}

void VulkanRenderer::finishDlssStart() {
    dlss_awaited_ = false;
    // Se habia dado por hecho que estaba: sin Ray Reconstruction, otros destinos.
    applyEffectiveGraphics();
    if (rayTargetsKey() != rt_targets_key_) targets_dirty_ = true;
    if (shadowMapOutdated()) shadow_map_dirty_ = settings_dirty_ = true;
    if (!targets_dirty_) configureVendorUpscaler();
}

bool VulkanRenderer::recordVendorUpscale(const vk::raii::CommandBuffer& cmd) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    const vk::Extent2D render = render_extent_;
    const bool dlss = graphics_.upscaler == Upscaler::Dlss;
    const bool ray_reconstruction = rr_ready_;
    if (ray_reconstruction && !rr_guides_this_frame_) {
        // Este frame no se trazo (la escena de rayos aun no esta, vista sin
        // luz): nada que limpiar, lo escala el TAA. Al volver, sin historia.
        vendor_reset_pending_ = true;
        return false;
    }

    // DLSS solo evalua si la resolucion interna cabe en su feature (la rehace
    // configureVendorUpscaler con los destinos): si no, el TAA este frame.
    if (dlss && !ray_reconstruction && !dlss_.fits(render.width, render.height)) {
        vendorUpscaleFailed("resolucion interna " + std::to_string(render.width) + "x" + std::to_string(render.height) +
                            " fuera de la feature");
        return false;
    }

    // 1) Vectores de movimiento completos (el cielo con la camara).
    pipelineBarrier(cmd, discardToAttachment(*upscaler_motion_.handle()));
    const core::Mat4 reproject = taa_reproject_;
    drawFullscreen(cmd, upscaler_motion_pass_, &upscaler_motion_sets_[0], upscaler_motion_, &reproject);
    // 1b) Mascara reactiva: la opacidad de los transparentes, del alfa de la
    // imagen HDR (ya es textura). FSR 3 la usa como reactive; DLSS, como
    // Bias Current Color Mask (RM-capas; render.DlssReactiveMask).
    const bool reactive = (graphics_.upscaler == Upscaler::Fsr3 ||
                           (graphics_.upscaler == Upscaler::Dlss && dlss_reactive_mask_)) &&
                          taa_reactive_strength_ > 0.0f && upscaler_reactive_.isValid();
    if (reactive) {
        pipelineBarrier(cmd, discardToAttachment(*upscaler_reactive_.handle()));
        // Tope 0,9 (como recomienda AMD: con 1 FSR no acumula nada alli).
        const Vec4 reactive_push{taa_reactive_strength_, 0.9f, 0.0f, 0.0f};
        drawFullscreen(cmd, upscaler_reactive_pass_, &upscaler_reactive_sets_[0], upscaler_reactive_, &reactive_push);
    }

    // 2) Entradas para leer (SHADER_READ_ONLY) y la salida para escribir (GENERAL).
    const vk::ImageSubresourceRange depth_range{gbuffer_.depth().aspect(), 0, 1, 0, 1};
    vk::ImageMemoryBarrier2 depth_in{};
    depth_in.srcStageMask = Stage::eAllCommands;
    depth_in.srcAccessMask = Access::eMemoryRead | Access::eMemoryWrite;
    depth_in.dstStageMask = Stage::eAllCommands;
    depth_in.dstAccessMask = Access::eMemoryRead;
    depth_in.oldLayout = compat::depthReadOnlyLayout();
    depth_in.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    depth_in.image = *gbuffer_.depth().handle();
    depth_in.subresourceRange = depth_range;
    vk::ImageMemoryBarrier2 out_in = colorBarrier(*upscale_target_.handle(), vk::ImageLayout::eUndefined,
                                                  vk::ImageLayout::eGeneral, Stage::eAllCommands, Access::eNone,
                                                  Stage::eAllCommands, Access::eMemoryRead | Access::eMemoryWrite);
    vk::ImageMemoryBarrier2 motion_read = writtenToSampled(*upscaler_motion_.handle());
    motion_read.dstStageMask = Stage::eAllCommands;
    if (reactive) {
        vk::ImageMemoryBarrier2 reactive_read = writtenToSampled(*upscaler_reactive_.handle());
        reactive_read.dstStageMask = Stage::eAllCommands;
        pipelineBarrier(cmd, {depth_in, out_in, motion_read, reactive_read});
    } else {
        pipelineBarrier(cmd, {depth_in, out_in, motion_read});
    }

    UpscaleDispatch d{};
    d.command_buffer = static_cast<VkCommandBuffer>(*cmd);
    const auto image = [](const VulkanImage& img, bool depth) {
        return UpscaleImage{static_cast<VkImage>(*img.handle()), static_cast<VkImageView>(*img.view()),
                            static_cast<VkFormat>(img.format()), img.extent().width, img.extent().height, depth};
    };
    d.color = image(scene_color_, false);
    d.depth = image(gbuffer_.depth(), true);
    d.motion = image(upscaler_motion_, false);
    if (reactive) d.reactive = image(upscaler_reactive_, false);
    d.output = image(upscale_target_, false);
    d.render_width = render.width;
    d.render_height = render.height;
    // La imagen se desplazo jitter_ndc * tamano / 2 pixeles (+x derecha, +y abajo).
    d.jitter_x = jitter_ndc_.x * 0.5f * static_cast<float>(render.width);
    d.jitter_y = jitter_ndc_.y * 0.5f * static_cast<float>(render.height);
    // (Tras frames con el TAA de respaldo, la historia del SDK es vieja.)
    d.reset = !taa_history_valid_ || vendor_reset_pending_;
    // La vista secundaria y el segundo ojo no avanzan el reloj (delta 0): un
    // frame normal para el escalador en vez de 0.1 ms.
    d.frame_ms = frame_delta_seconds_ > 0.0f ? std::max(frame_delta_seconds_, 0.0001f) * 1000.0f : 16.7f;
    d.near_plane = camera_near_;
    d.far_plane = camera_far_;
    d.fov_y = camera_fov_;
    if (ray_reconstruction) {
        d.diffuse_albedo = image(rr_diffuse_albedo_, false);
        d.specular_albedo = image(rr_specular_albedo_, false);
        d.normal_roughness = image(rr_normal_roughness_, false);
    }
    const bool ok = ray_reconstruction ? dlss_.evaluateRayReconstruction(d) : dlss ? dlss_.evaluate(d) : fsr3_.dispatch(d);

    // 3) La profundidad vuelve a como la leen los demas; la salida, a textura.
    vk::ImageMemoryBarrier2 depth_back = depth_in;
    depth_back.oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    depth_back.newLayout = compat::depthReadOnlyLayout();
    depth_back.srcAccessMask = Access::eMemoryRead | Access::eMemoryWrite;
    if (ok) {
        taa_history_valid_ = true;
        vendor_reset_pending_ = false;
        vendor_failed_frames_ = 0;
        vk::ImageMemoryBarrier2 out_back = colorBarrier(*upscale_target_.handle(), vk::ImageLayout::eGeneral,
                                                        vk::ImageLayout::eShaderReadOnlyOptimal, Stage::eAllCommands,
                                                        Access::eMemoryWrite, Stage::eFragmentShader | Stage::eComputeShader,
                                                        Access::eShaderSampledRead);
        pipelineBarrier(cmd, {depth_back, out_back});
        return true;
    }
    // El SDK no escribio la salida (antes quedaba sin escribir: negra o
    // basura): vuelve a destino de color y la escribe el TAA del motor.
    vk::ImageMemoryBarrier2 out_retry = discardToAttachment(*upscale_target_.handle());
    out_retry.srcStageMask = Stage::eAllCommands;
    out_retry.srcAccessMask = Access::eMemoryRead | Access::eMemoryWrite;
    pipelineBarrier(cmd, {depth_back, out_retry});
    vendorUpscaleFailed(dlss ? "NGX " + dlss_.lastError() : std::string("ffxDispatch"));
    return false;
}

// El escalador del fabricante no escribio este frame: lo hace el TAA del
// motor (sin la historia del SDK). Si falla varios frames seguidos se deja el
// TAA hasta que se rehagan los destinos (otro tamano, otro paso del
// presupuesto, otros ajustes), con el motivo en upscalerStatus().
void VulkanRenderer::vendorUpscaleFailed(const std::string& reason) {
    taa_history_valid_ = false;
    vendor_reset_pending_ = true;
    if (++vendor_failed_frames_ < 3) return;
    vendor_upscaler_ = false;
    if (rr_ready_) {
        // Sin quien limpie el ruido no se traza: la iluminacion de siempre.
        rr_ready_ = false;
        rr_error_ = "Ray Reconstruction no escribio la imagen (" + reason + ")";
    }
    upscaler_status_ = std::string(graphics_.upscaler == Upscaler::Dlss ? "DLSS" : "FSR 3") + " no escalo (" + reason +
                       "): se usa TAA";
    std::cerr << "[Vulkan] " << upscaler_status_ << "\n";
}

bool VulkanRenderer::earlyPostChain() const {
    static const bool disabled = std::getenv("CRAMION_NO_EARLY_POST") != nullptr;
    return !disabled && upscaling_ && activeUpscaler() == Upscaler::Fsr1 && !vendor_upscaler_ && !isolated() &&
           !secondary_view_ && xr_eye_target_ < 0 && render_texture_target_ < 0 && !post_.bloom &&
           post_.lens_flare <= 0.0f &&  // los destellos leen el bloom (que aqui no se graba)
           !post_.light_shafts && !post_.depth_of_field && !post_.motion_blur &&
           // Auto-exposicion: con su histograma sobre la imagen interna (barato).
           (!post_.auto_exposure || !early_histogram_sets_.empty()) && !early_composite_sets_.empty();
}

// Cadena corta de FSR 1: la composicion (tonemap, color, vineta) a la
// resolucion interna y en 8 bits; EASU y RCAS despues, sobre esa imagen. El
// FXAA sigue en la presentacion, a la resolucion de pantalla: a la interna
// (como sugiere AMD) suavizaba un pixel que el escalado agrandaba y la imagen
// salia mas blanda. Antes EASU y RCAS escribian dos imagenes HDR de
// 16 bits a la resolucion de pantalla y la composicion y el FXAA trabajaban
// tambien a esa resolucion: en una GPU integrada, ancho de banda que sobraba.
// Solo sin efectos que necesiten la imagen HDR de pantalla (earlyPostChain).
//
// Esta primera mitad, la imagen compuesta a la resolucion interna (early_ldr_),
// es tambien la del pipeline PSX.
void VulkanRenderer::recordEarlyComposite(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    // El bloom y los rayos de luz no se graban en esta cadena (la composicion
    // no los lee: settings.exposure.y y tone.x = 0), pero sus descriptores
    // tienen que ver las imagenes como textura: recien creadas pasan una vez
    // de Undefined a textura.
    std::array<vk::ImageMemoryBarrier2, 3> barriers{};
    std::uint32_t barrier_count = 0;
    barriers[barrier_count++] = writtenToSampled(*scene_color_.handle());
    // La lee tambien el histograma de la auto-exposicion (compute).
    barriers[0].dstStageMask |= vk::PipelineStageFlagBits2::eComputeShader;
    const auto to_texture_once = [&](const VulkanImage& image, bool& ready) {
        if (ready) return;
        barriers[barrier_count++] = colorBarrier(*image.handle(), vk::ImageLayout::eUndefined,
                                                 vk::ImageLayout::eShaderReadOnlyOptimal,
                                                 vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                                 vk::PipelineStageFlagBits2::eFragmentShader,
                                                 vk::AccessFlagBits2::eShaderSampledRead);
        ready = true;
    };
    to_texture_once(bloom_levels_[0], bloom_ready_);
    to_texture_once(light_shafts_, light_shafts_ready_);
    pipelineBarrier(cmd, vk::ArrayProxy<const vk::ImageMemoryBarrier2>(barrier_count, barriers.data()));
    light_shafts_drawn_ = false;
    if (!post_.auto_exposure || early_histogram_sets_.empty()) {
        exposure_reset_pending_ = true;  // sin auto-exposicion (como con la cadena normal apagada)
    } else if (!secondary_view_) {
        // Histograma y adaptacion sobre la imagen HDR interna (ya es textura:
        // barrera de arriba); la composicion lee la exposicion que deja.
        recordAutoExposurePass(cmd, early_histogram_sets_[0], scene_color_.extent());
        markPass(cmd, frame_index, "Auto-exposicion");
    }
    recordCompositeTo(cmd, frame_index, early_ldr_, early_composite_sets_[frame_index]);
    markPass(cmd, frame_index, "Composicion");
}

// Final del pipeline PSX: la imagen virtual compuesta, su post-procesado
// (recordPsxGrade) y, con su trama, sus pocos bits de color y sus pixeles
// nitidos (y la cinta y el televisor, si se piden), a ldr_color_, que es lo que
// lee todo lo de despues.
void VulkanRenderer::recordPsxPost(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (!ensurePsxPresent()) {
        recordEarlyPostChain(cmd, frame_index);  // sin su shader: la imagen, al menos
        return;
    }
    recordEarlyComposite(cmd, frame_index);
    const std::size_t source = recordPsxGrade(cmd, frame_index);
    const vk::Extent2D image = early_ldr_.extent();
    const vk::Extent2D window = ldr_color_.extent();
    const bool styled = psxNow();  // los modos de depuracion, tal cual
    // Una Render Texture sale luego dentro de la imagen: la cinta, el fundido y
    // el televisor le llegan con ella. Y en el casco, cada ojo no es una tele.
    const bool screen = styled && render_texture_target_ < 0;
    const bool flat = screen && !xr_view_frame_ && xr_eye_target_ < 0;
    const PsxPostSettings& p = post_.psx;
    GpuPsxPresentPush push{};
    push.size = Vec4{static_cast<float>(image.width), static_cast<float>(image.height), static_cast<float>(window.width),
                     static_cast<float>(window.height)};
    // (El reloj, sin crecer para siempre: el ruido lo pide con decimales.)
    push.look = Vec4{styled ? static_cast<float>(psx_.color_bits) : 8.0f, psx_.dither, flat ? std::clamp(p.vhs, 0.0f, 1.0f) : 0.0f,
                     std::fmod(weather_time_, 512.0f)};
    const float crt = flat ? psx_.crt : 0.0f;
    push.tube = Vec4{crt * psx_.crt_curve, crt * psx_.crt_scanlines, crt * psx_.crt_phosphor, crt * psx_.crt_bleed};
    push.fade = toVec4(p.fade_color, screen ? std::clamp(p.fade, 0.0f, 1.0f) : 0.0f);
    pipelineBarrier(cmd, discardToAttachment(*ldr_color_.handle()));
    drawFullscreen(cmd, psx_present_pass_, &psx_present_sets_[source], ldr_color_, &push);
    pipelineBarrier(cmd, writtenToSampled(*ldr_color_.handle()));
    markPass(cmd, frame_index, "Salida PSX");
}

// El post-procesado propio del PSX (PsxPostSettings), en la imagen virtual.
// Devuelve la que hay que ensenar: la compuesta si no hay nada que hacerle.
std::size_t VulkanRenderer::recordPsxGrade(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    const PsxPostSettings& p = post_.psx;
    if (!psxNow() || render_texture_target_ >= 0 || psxPostNeutral(p) || !ensurePsxPost(cmd)) {
        if (!secondary_view_) psx_post_last_ = -1;
        return 0;
    }
    // Lo que mira la imagen de antes es solo de la vista principal, y no en el
    // casco: una estela o una imagen quieta a un palmo de los ojos marea.
    const bool headset = xr_view_frame_ || xr_eye_target_ >= 0;
    const bool history = !secondary_view_ && !headset;
    if (history) {
        if (psx_post_last_ >= 0 && frame_count_ > psx_post_frame_ + 1000) psx_post_last_ = -1;  // de hace mucho
        psx_post_age_ += std::clamp(frame_delta_seconds_, 0.0f, 0.25f);
        const float period = p.frame_rate > 0 ? 1.0f / static_cast<float>(std::clamp(p.frame_rate, 1, 240)) : 0.0f;
        // Imagenes por segundo: entre una y otra, la de antes. (Con un pelo de
        // margen: a 30 en una pantalla de 60 tocan dos frames justos.)
        if (psx_post_last_ >= 0 && psx_post_age_ < period - 0.002f) return 1 + static_cast<std::size_t>(psx_post_last_);
    }
    const float elapsed = history ? psx_post_age_ : 0.0f;
    if (history) {
        const float turns = psx_wave_phase_ + elapsed * std::clamp(p.wave_speed, -20.0f, 20.0f);
        psx_wave_phase_ = turns - std::floor(turns);
        // Lo que sobra del periodo cuenta para la siguiente: el ritmo no se
        // atrasa. Y si se quedo atras del todo, se empieza de nuevo.
        const float period = p.frame_rate > 0 ? 1.0f / static_cast<float>(std::clamp(p.frame_rate, 1, 240)) : 0.0f;
        psx_post_age_ = period > 0.0f && elapsed < 2.0f * period ? std::max(elapsed - period, 0.0f) : 0.0f;
        psx_field_ ^= 1u;
    }
    const std::size_t target = history ? (psx_post_last_ == 0 ? 1u : 0u) : kPsxOtherView;
    const bool previous = history && psx_post_last_ >= 0;
    const auto packed = [](const core::Vec3& c) {
        const auto byte = [](float value) {
            return static_cast<std::uint32_t>(std::lround(std::clamp(value == value ? value : 0.0f, 0.0f, 1.0f) * 255.0f));
        };
        return byte(c.x) | byte(c.y) << 8 | byte(c.z) << 16 | 255u << 24;
    };
    const vk::Extent2D size = early_ldr_.extent();
    // Los mandos en pixeles van con la imagen de 240 lineas: con mas, lo mismo a la vista.
    const float scale = std::max(static_cast<float>(size.height) / 240.0f, 0.5f);
    GpuPsxPostPush push{};
    push.size = Vec4{static_cast<float>(size.width), static_cast<float>(size.height), std::fmod(weather_time_, 512.0f),
                     static_cast<float>(frame_count_ % 1021)};
    // El tinte puede pasar de 1 (aclara): lo que pasa va en el brillo.
    const float strongest = std::max(p.tint.x, std::max(p.tint.y, std::max(p.tint.z, 1.0f)));
    push.grade = Vec4{std::clamp(p.brightness, 0.0f, 8.0f) * strongest, std::clamp(p.contrast, 0.0f, 4.0f),
                      std::clamp(p.saturation, 0.0f, 4.0f), 1.0f / std::clamp(p.gamma, 0.1f, 8.0f)};
    push.color = Vec4{std::clamp(p.duotone, 0.0f, 1.0f), std::max(p.bloom, 0.0f), std::clamp(p.bloom_threshold, 0.0f, 0.99f),
                      std::clamp(p.vignette, 0.0f, 1.0f)};
    push.image.x = std::clamp(p.noise, 0.0f, 1.0f);
    push.image.y = headset ? 0.0f : std::max(p.fringe, 0.0f) * scale;
    push.image.z = previous && p.ghosting > 0.0f ? std::pow(std::clamp(p.ghosting, 0.0f, 0.98f), elapsed * 30.0f) : 0.0f;
    push.wave = Vec4{headset ? 0.0f : std::max(p.wave, 0.0f) * scale, 1.0f / (std::max(p.wave_length, 1.0f) * scale), psx_wave_phase_,
                     std::max(std::round(static_cast<float>(std::clamp(p.mosaic, 1, 128)) * scale), 1.0f)};
    push.inks[0] = packed(p.tint * (1.0f / strongest));
    push.inks[1] = packed(p.duotone_dark);
    push.inks[2] = packed(p.duotone_light);
    push.inks[3] = packed(p.vignette_color);
    push.lines[0] = previous && p.interlace ? 1u + psx_field_ : 0u;
    pipelineBarrier(cmd, discardToAttachment(*psx_post_images_[target].handle()));
    drawFullscreen(cmd, psx_post_pass_, &psx_post_sets_[target], psx_post_images_[target], &push);
    pipelineBarrier(cmd, writtenToSampled(*psx_post_images_[target].handle()));
    markPass(cmd, frame_index, "Post-procesado PSX");
    if (history) {
        psx_post_last_ = static_cast<int>(target);
        psx_post_frame_ = frame_count_;
    }
    return 1 + target;
}

void VulkanRenderer::recordEarlyPostChain(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    recordEarlyComposite(cmd, frame_index);
    const auto bits = [](float value) {
        std::uint32_t result = 0;
        std::memcpy(&result, &value, sizeof(result));
        return result;
    };
    // EASU (interna -> pantalla) y RCAS a ldr_color_, que es lo que lee todo lo de despues.
    const vk::Extent2D render = early_ldr_.extent();
    const vk::Extent2D output = early_upscaled_.extent();
    const float in_w = static_cast<float>(render.width);
    const float in_h = static_cast<float>(render.height);
    const float out_w = static_cast<float>(output.width);
    const float out_h = static_cast<float>(output.height);
    GpuEasuPush push{};
    push.con[0] = bits(in_w / out_w);
    push.con[1] = bits(in_h / out_h);
    push.con[2] = bits(0.5f * in_w / out_w - 0.5f);
    push.con[3] = bits(0.5f * in_h / out_h - 0.5f);
    push.con[4] = bits(1.0f / in_w);
    push.con[5] = bits(1.0f / in_h);
    push.con[6] = bits(1.0f / in_w);
    push.con[7] = bits(-1.0f / in_h);
    push.con[8] = bits(-1.0f / in_w);
    push.con[9] = bits(2.0f / in_h);
    push.con[10] = bits(1.0f / in_w);
    push.con[11] = bits(2.0f / in_h);
    push.con[12] = bits(0.0f);
    push.con[13] = bits(4.0f / in_h);
    push.con[15] = mobile_level_ == 0 ? 1u : 0u;  // bilineal en el movil en Baja (fsr_easu_ldr.frag)
    const float sharpness = std::clamp(graphics_.sharpness, 0.0f, 1.0f);
    if (mobile_level_ == 0) {
        // Movil en Baja: el escalado bilineal directo a ldr_color_, sin la
        // nitidez (RCAS): un pase menos a la resolucion de pantalla.
        pipelineBarrier(cmd, discardToAttachment(*ldr_color_.handle()));
        drawFullscreen(cmd, easu_ldr_pass_, &early_easu_sets_[0], ldr_color_, &push);
        pipelineBarrier(cmd, writtenToSampled(*ldr_color_.handle()));
        markPass(cmd, frame_index, "FSR 1");
        return;
    }
    pipelineBarrier(cmd, discardToAttachment(*early_upscaled_.handle()));
    drawFullscreen(cmd, easu_ldr_pass_, &early_easu_sets_[0], early_upscaled_, &push);
    pipelineBarrier(cmd, writtenToSampled(*early_upscaled_.handle()));
    GpuRcasPush rcas{};
    rcas.con[0] = bits(std::exp2(-(1.0f - sharpness) * 2.0f));
    rcas.bypass = sharpness <= 0.001f ? 1u : 0u;
    pipelineBarrier(cmd, discardToAttachment(*ldr_color_.handle()));
    drawFullscreen(cmd, rcas_ldr_pass_, &early_rcas_sets_[0], ldr_color_, &rcas);
    pipelineBarrier(cmd, writtenToSampled(*ldr_color_.handle()));
    markPass(cmd, frame_index, "FSR 1");
}

void VulkanRenderer::recordUpscalePass(const vk::raii::CommandBuffer& cmd) {
    const vk::Extent2D render = render_extent_;
    const vk::Extent2D output = upscale_target_.extent();
    const auto bits = [](float value) {
        std::uint32_t result = 0;
        std::memcpy(&result, &value, sizeof(result));
        return result;
    };

    vk::ImageMemoryBarrier2 scene_read = writtenToSampled(*scene_color_.handle());
    scene_read.dstStageMask |= vk::PipelineStageFlagBits2::eComputeShader;
    pipelineBarrier(cmd, {scene_read, discardToAttachment(*upscale_target_.handle())});

    // FSR 3 / DLSS; si no escribieron la salida (recordVendorUpscale), el TAA.
    if (vendor_upscaler_ && !isolated() && recordVendorUpscale(cmd)) {
    } else if (graphics_.upscaler == Upscaler::Fsr1) {
        // Constantes de FsrEasuCon (ffx_fsr1.h).
        const float in_w = static_cast<float>(render.width);
        const float in_h = static_cast<float>(render.height);
        const float out_w = static_cast<float>(output.width);
        const float out_h = static_cast<float>(output.height);
        GpuEasuPush push{};
        push.con[0] = bits(in_w / out_w);
        push.con[1] = bits(in_h / out_h);
        push.con[2] = bits(0.5f * in_w / out_w - 0.5f);
        push.con[3] = bits(0.5f * in_h / out_h - 0.5f);
        push.con[4] = bits(1.0f / in_w);
        push.con[5] = bits(1.0f / in_h);
        push.con[6] = bits(1.0f / in_w);
        push.con[7] = bits(-1.0f / in_h);
        push.con[8] = bits(-1.0f / in_w);
        push.con[9] = bits(2.0f / in_h);
        push.con[10] = bits(1.0f / in_w);
        push.con[11] = bits(2.0f / in_h);
        push.con[12] = bits(0.0f);
        push.con[13] = bits(4.0f / in_h);
        drawFullscreen(cmd, easu_pass_, &easu_sets_[0], upscale_target_, &push);
        pipelineBarrier(cmd, writtenToSampled(*upscale_target_.handle()));
    } else {
        GpuTaaPush push{};
        push.render_size = Vec4{static_cast<float>(render.width), static_cast<float>(render.height),
                                1.0f / static_cast<float>(render.width), 1.0f / static_cast<float>(render.height)};
        push.output_size = Vec4{static_cast<float>(output.width), static_cast<float>(output.height),
                                1.0f / static_cast<float>(output.width), 1.0f / static_cast<float>(output.height)};
        push.jitter = isolated() ? Vec4{} : Vec4{jitter_ndc_.x * 0.5f, jitter_ndc_.y * 0.5f, taa_history_valid_ ? 1.0f : 0.0f, 0.0f};
        push.reproject = taa_reproject_;
        // Pesos del frame nuevo y mascara reactiva (render.taa.*). Fuera de la
        // vista principal el alfa no es la mascara (es una distancia).
        push.params = Vec4{taa_frame_weight_, taa_reactive_weight_, isolated() ? 0.0f : taa_reactive_strength_, 0.0f};
        drawFullscreen(cmd, taa_pass_, &taa_sets_[eyeSet()], upscale_target_, &push);
        if (isolated()) {
            pipelineBarrier(cmd, writtenToSampled(*upscale_target_.handle()));
        } else {

        // Historia del frame siguiente (antes de la nitidez).
        pipelineBarrier(cmd, {colorBarrier(*upscale_target_.handle(), vk::ImageLayout::eColorAttachmentOptimal,
                                           vk::ImageLayout::eTransferSrcOptimal,
                                           vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                           vk::AccessFlagBits2::eColorAttachmentWrite,
                                           vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead),
                              colorBarrier(*taa_history_.handle(), vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::ImageLayout::eTransferDstOptimal,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead,
                                           vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite)});
        vk::ImageCopy region{};
        region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.dstSubresource = region.srcSubresource;
        region.extent = vk::Extent3D{output.width, output.height, 1};
        cmd.copyImage(*upscale_target_.handle(), vk::ImageLayout::eTransferSrcOptimal, *taa_history_.handle(),
                      vk::ImageLayout::eTransferDstOptimal, region);
        pipelineBarrier(cmd, {colorBarrier(*upscale_target_.handle(), vk::ImageLayout::eTransferSrcOptimal,
                                           vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead),
                              colorBarrier(*taa_history_.handle(), vk::ImageLayout::eTransferDstOptimal,
                                           vk::ImageLayout::eShaderReadOnlyOptimal,
                                           vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferWrite,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead)});
        taa_history_valid_ = true;
        }
    }

    // Nitidez (RCAS): 0 = sin tocar, 1 = la maxima de FSR.
    const float sharpness = std::clamp(graphics_.sharpness, 0.0f, 1.0f);
    GpuRcasPush rcas{};
    rcas.con[0] = bits(std::exp2(-(1.0f - sharpness) * 2.0f));
    rcas.bypass = sharpness <= 0.001f ? 1u : 0u;
    pipelineBarrier(cmd, discardToAttachment(*upscaled_color_.handle()));
    drawFullscreen(cmd, rcas_pass_, &rcas_sets_[0], upscaled_color_, &rcas);
    // (El bloom la pasa a textura: es postSource().)
}

void VulkanRenderer::recordBloomPass(const vk::raii::CommandBuffer& cmd) {
    const vk::Extent2D screen = outputExtent();

    // La imagen HDR pasa a textura; todos los niveles se reescriben enteros.
    // La imagen HDR la leen tambien los rayos de luz y el histograma de la
    // exposicion (compute shader).
    std::array<vk::ImageMemoryBarrier2, kBloomLevels + 1> barriers{};
    barriers[0] = writtenToSampled(*postSource().handle());
    barriers[0].dstStageMask |= vk::PipelineStageFlagBits2::eComputeShader;
    // Apagado (y sin destellos del sol, que tambien lo leen): la composicion
    // no lo lee (composite.frag, settings.exposure.y = 0), asi que no se
    // dibuja. Antes se hacian igual las bajadas y subidas cada frame. El nivel
    // 0 solo tiene que estar como textura para su descriptor; recien creado
    // pasa una vez de Undefined a textura (su contenido no se lee).
    if (!post_.bloom && post_.lens_flare <= 0.0f) {
        if (!bloom_ready_) {
            barriers[1] = colorBarrier(*bloom_levels_[0].handle(), vk::ImageLayout::eUndefined,
                                       vk::ImageLayout::eShaderReadOnlyOptimal,
                                       vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                       vk::PipelineStageFlagBits2::eFragmentShader,
                                       vk::AccessFlagBits2::eShaderSampledRead);
            pipelineBarrier(cmd, vk::ArrayProxy<const vk::ImageMemoryBarrier2>(2, barriers.data()));
            bloom_ready_ = true;
        } else {
            pipelineBarrier(cmd, barriers[0]);
        }
        return;
    }
    bloom_ready_ = true;
    for (std::uint32_t level = 0; level < kBloomLevels; ++level) {
        barriers[level + 1] = discardToAttachment(*bloom_levels_[level].handle());
    }
    pipelineBarrier(cmd, barriers);

    // --- Bajada: pantalla -> 1/2 -> 1/4 -> ... ---
    for (std::uint32_t level = 0; level < kBloomLevels; ++level) {
        const vk::Extent2D source_extent =
            (level == 0) ? screen : bloomLevelExtent(screen, level - 1);

        GpuBloomPush push{};
        push.source_texel = inverseExtent(source_extent);
        push.first_level = (level == 0) ? 1.0f : 0.0f;
        // En la bajada, el ultimo campo es el umbral (solo el primer nivel).
        push.radius = std::max(post_.bloom_threshold, 0.0f);
        drawFullscreen(cmd, bloom_down_pass_, &bloom_down_sets_[level], bloom_levels_[level],
                       &push);

        pipelineBarrier(cmd, writtenToSampled(*bloom_levels_[level].handle()));
    }

    // --- Subida: cada nivel se suma, filtrado, al del doble de tamano ---
    for (std::uint32_t level = kBloomLevels - 1; level > 0; --level) {
        const VulkanImage& target = bloom_levels_[level - 1];

        // El destino ya tiene su resultado de la bajada, que se conserva
        // (mezcla aditiva): lectura + escritura del attachment.
        pipelineBarrier(cmd, colorBarrier(*target.handle(),
                                          vk::ImageLayout::eShaderReadOnlyOptimal,
                                          vk::ImageLayout::eColorAttachmentOptimal,
                                          vk::PipelineStageFlagBits2::eFragmentShader,
                                          vk::AccessFlagBits2::eShaderSampledRead,
                                          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                          vk::AccessFlagBits2::eColorAttachmentRead |
                                              vk::AccessFlagBits2::eColorAttachmentWrite));

        GpuBloomPush push{};
        push.source_texel = inverseExtent(bloomLevelExtent(screen, level));
        push.radius = std::clamp(post_.bloom_scatter, 0.1f, 4.0f);
        drawFullscreen(cmd, bloom_up_pass_, &bloom_up_sets_[level - 1], target, &push,
                       /*load=*/true);

        pipelineBarrier(cmd, writtenToSampled(*target.handle()));
    }
}

void VulkanRenderer::recordSkyLutPass(const vk::raii::CommandBuffer& cmd) {
    // Suelo del entorno mojado: la pelicula de agua de la humedad y los
    // charcos (mismas cantidades que la pasada de geometria).
    const bool raining = rain_enabled_ && rainAvailable();
    const float ground_wet =
        raining ? std::min(0.25f * wetness_ + 0.45f * puddles_, 0.7f) : 0.0f;

    // Nada cambio (la hora quieta, el mismo cielo): la LUT y el IBL de antes
    // siguen valiendo y siguen como texturas. Rehacer el IBL prefiltra 6
    // caras x 6 niveles por compute: en una GPU integrada o de movil eran
    // milisegundos cada frame para obtener lo mismo.
    const std::array<float, 16> signature = {
        sky_push_.sun.x,          sky_push_.sun.y,          sky_push_.sun.z,       sky_push_.sun.w,
        sky_push_.moon.x,         sky_push_.moon.y,         sky_push_.moon.z,      sky_push_.moon.w,
        ibl_light_radiance_.x,    ibl_light_radiance_.y,    ibl_light_radiance_.z, ibl_to_light_.x,
        ibl_to_light_.y,          ibl_to_light_.z,          ground_wet,
        static_cast<float>(environmentActive() ? environment_generation_ + 1u : 0u)};
    // El color del cielo del componente Sky (degradado, tinte del sol) tambien.
    std::array<std::uint32_t, kSkyCustomWords> custom_signature{};
    static_assert(sizeof(custom_signature) == sizeof(GpuSkyPush) - offsetof(GpuSkyPush, custom));
    std::memcpy(custom_signature.data(), &sky_push_.custom, sizeof(custom_signature));
    if (!capturing_ && sky_recorded_once_ && signature == sky_signature_ &&
        custom_signature == sky_custom_signature_) {
        return;
    }

    // Movil: el cielo y el IBL cambian despacio; se rehacen 1 de cada 8
    // frames (el resto se usan los de antes, que siguen como texturas).
    // UNLIT, PSX: 1 de cada 30.
    if (((mobile_level_ >= 0 && mobile_level_ < 3) || simpleLighting()) && !capturing_) {
        if (sky_frames_skipped_ < (simpleLighting() ? 29 : 7) && sky_recorded_once_) {
            ++sky_frames_skipped_;
            return;
        }
        sky_frames_skipped_ = 0;
        sky_recorded_once_ = true;
    }
    pipelineBarrier(cmd, discardToAttachment(*sky_lut_.handle()));
    drawFullscreen(cmd, sky_lut_pass_, nullptr, sky_lut_, &sky_push_);

    // La leen la iluminacion (fragment) y el IBL (compute).
    vk::ImageMemoryBarrier2 to_sampled = writtenToSampled(*sky_lut_.handle());
    to_sampled.dstStageMask |= vk::PipelineStageFlagBits2::eComputeShader;
    pipelineBarrier(cmd, to_sampled);

    ibl_probe_.record(cmd, ibl_light_radiance_, ibl_to_light_, environmentActive(), ground_wet);
    if (!capturing_) {
        sky_signature_ = signature;
        sky_custom_signature_ = custom_signature;
        sky_recorded_once_ = true;
    }
}

void VulkanRenderer::placeRainMap() {
    // (Los datos de la lluvia de este cuadro se suben antes de dibujar el mapa: la
    // colocacion se decide aqui, para que los dos hablen del mismo.)
    rain_map_due_ = false;
    if (isolated() || xrSecondEye() || capturing_) return;
    const bool voxels = !voxel_pass_.empty();
    if (!rainAvailable() && !waterAvailable() && !precipitation_.needsRainMap()) return;
    if (actor_draws_.empty() && !voxels && terrain_pass_.empty()) return;
    const bool falling = precipitation_.rain > 0.0f || precipitation_.snow > 0.0f || precipitation_.dust > 0.0f;
    // Lloviendo se rehace cada pocos cuadros: un coche, una puerta o un puente
    // levadizo tapan la lluvia donde estan, no donde estaban.
    constexpr std::uint32_t kFallingFrames = 10;
    constexpr std::uint32_t kVoxelFrames = 20;
    ++rain_map_frames_;
    if (rain_map_ready_) {
        const float dx = camera_position_.x - rain_map_center_.x, dz = camera_position_.z - rain_map_center_.z;
        const bool moved = rain_map_follows_ && (dx * dx + dz * dz > 24.0f * 24.0f ||
                                                 std::abs(camera_position_.y - rain_map_center_.y) > 60.0f);
        const bool edited = voxels && rain_map_voxels_dirty_ && rain_map_frames_ >= kVoxelFrames;
        const bool again = falling && rain_map_frames_ >= (voxels ? kVoxelFrames : kFallingFrames);
        if (!moved && !edited && !again) return;
    }

    // --- Caja del escenario ---
    // (world_box de cada escenario: las cajas de LOD0 solo estan en los que se ven con LOD0.)
    Vec3 low{1e30f, 1e30f, 1e30f};
    Vec3 high{-1e30f, -1e30f, -1e30f};
    bool follows = voxels || !terrain_pass_.empty();
    bool any_scenery = false;
    constexpr float kFollowHalf = 96.0f;  // 192 m: 2048 px = ~9 cm por texel
    if (!follows) {
        for (const ActorDraw& draw : actor_draws_) {
            if (!draw.per_submesh || skinned_models_[draw.model].submeshes().empty()) continue;
            const core::Aabb& box = draw.world_box;
            low = Vec3{std::min(low.x, box.min.x), std::min(low.y, box.min.y), std::min(low.z, box.min.z)};
            high = Vec3{std::max(high.x, box.max.x), std::max(high.y, box.max.y), std::max(high.z, box.max.z)};
            any_scenery = true;
            // Mas grande que el mapa que sigue a la camara: se usa ese. (Con uno para
            // todo el mundo, en uno de kilometros cada texel media metros y la lluvia
            // atravesaba los techos.)
            if (high.x - low.x > 2.0f * kFollowHalf || high.z - low.z > 2.0f * kFollowHalf || high.y - low.y > 240.0f) {
                follows = true;
                break;
            }
        }
        if (!any_scenery) return;  // Solo actores animados: nada que cubra.
    }

    Vec3 center;
    Vec3 eye;
    float half = 0.0f;
    float height = 0.0f;
    if (follows) {
        // Un cuadrado alrededor de la camara, alineado a 8 m para que el mapa no tiemble al rehacerlo.
        center = Vec3{std::floor(camera_position_.x / 8.0f) * 8.0f, camera_position_.y,
                      std::floor(camera_position_.z / 8.0f) * 8.0f};
        if (rain_map_ready_ && rain_map_follows_) {
            // Rehacerlo en el mismo sitio mientras valga: la linea de lo mojado no baila.
            const float dx = camera_position_.x - rain_map_center_.x, dz = camera_position_.z - rain_map_center_.z;
            if (dx * dx + dz * dz <= 24.0f * 24.0f && std::abs(camera_position_.y - rain_map_center_.y) <= 60.0f) center = rain_map_center_;
        }
        half = kFollowHalf;
        eye = Vec3{center.x, center.y + 140.0f, center.z};
        height = 280.0f;
    } else {
        center = (low + high) * 0.5f;
        half = std::max(high.x - low.x, high.z - low.z) * 0.5f + 1.0f;
        height = high.y - low.y + 20.0f;
        eye = Vec3{center.x, high.y + 10.0f, center.z};
    }

    // La lluvia no cae a plomo: el mapa se mira en la direccion en que cae, y entra
    // por el lado del viento bajo un alero y deja seco el otro. Con calma: las
    // rachas no mueven la linea de lo mojado.
    Vec3 lean{};
    if (falling) {
        constexpr float kFall = 7.0f;   // m/s: lo que cae una gota corriente
        constexpr float kMost = 0.9f;   // unos 42 grados
        lean = Vec3{precipitation_.wind.x / kFall, 0.0f, precipitation_.wind.z / kFall};
        const float much = std::sqrt(lean.x * lean.x + lean.z * lean.z);
        if (much > kMost) lean = lean * (kMost / much);
        if (rain_map_ready_) lean = rain_lean_ + (lean - rain_lean_) * 0.04f;
    } else if (rain_map_ready_) {
        lean = rain_lean_;  // (ha dejado de llover: lo mojado se queda como estaba)
    }
    rain_lean_ = lean;
    // (Inclinado, lo alto y lo bajo del escenario se corren de lado: que quepan.)
    if (!follows) half += 0.5f * height * std::sqrt(lean.x * lean.x + lean.z * lean.z);
    core::Mat4 along = core::Mat4::identity();  // lo que cae por el mismo sitio, a la misma columna
    along.m[1][0] = lean.x;
    along.m[1][2] = lean.z;
    along.m[3][0] = -lean.x * center.y;
    along.m[3][2] = -lean.z * center.y;
    const core::Mat4 view = core::lookAt(eye, Vec3{center.x, eye.y - height, center.z}, Vec3{0.0f, 0.0f, -1.0f});
    rain_view_projection_ = core::orthographic(-half, half, -half, half, 0.0f, height) * view * along;
    rain_map_center_ = center;
    rain_map_follows_ = follows;
    rain_map_voxels_dirty_ = false;
    rain_map_frames_ = 0;
    rain_map_height_ = height;
    rain_map_half_ = half;
    rain_map_due_ = true;
}

// Un trozo del mapa de lluvia, el de encima de la camara, a la CPU.
void VulkanRenderer::recordLensProbe(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index) {
    if (frame_index >= lens_probes_.size()) return;
    const vk::Format format = rain_map_.format();
    if (format != vk::Format::eD32Sfloat && format != vk::Format::eD16Unorm) return;
    LensProbe& probe = lens_probes_[frame_index];
    const Vec4 clip = rain_view_projection_ * toVec4(camera_position_, 1.0f);
    const float size = static_cast<float>(kRainMapSize);
    const float x = (clip.x * 0.5f + 0.5f) * size, y = (clip.y * 0.5f + 0.5f) * size;
    const float margin = static_cast<float>(kLensProbe);
    if (!(x > margin && y > margin && x < size - margin && y < size - margin)) return;
    vk::BufferImageCopy region{};
    region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eDepth, 0, 0, 1};
    region.imageOffset = vk::Offset3D{static_cast<std::int32_t>(x) - static_cast<std::int32_t>(kLensProbe / 2),
                                      static_cast<std::int32_t>(y) - static_cast<std::int32_t>(kLensProbe / 2), 0};
    region.imageExtent = vk::Extent3D{kLensProbe, kLensProbe, 1};
    cmd.copyImageToBuffer(*rain_map_.handle(), vk::ImageLayout::eTransferSrcOptimal, *probe.texels.handle(), region);
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eHost,
                  vk::AccessFlagBits2::eHostRead);
    probe.camera_depth = clip.z;
    probe.written = true;
}

// La lente se moja en un par de segundos a la intemperie y se seca despacio a cubierto.
void VulkanRenderer::updateLensRain() {
    if (isolated() || capturing_ || secondary_view_ || xrSecondEye()) return;
    if (current_frame_ < lens_probes_.size() && lens_probes_[current_frame_].written) {
        // (la fence de este hueco ya paso: la copia esta entera)
        LensProbe& probe = lens_probes_[current_frame_];
        probe.written = false;
        const auto* bytes = static_cast<const std::uint8_t*>(probe.texels.mapped());
        const bool wide = rain_map_.format() == vk::Format::eD32Sfloat;
        const float limit = probe.camera_depth - 0.25f / std::max(rain_map_height_, 1.0f);
        std::uint32_t open = 0;
        for (std::uint32_t i = 0; i < kLensProbe * kLensProbe; ++i) {
            float depth = 1.0f;
            if (wide) {
                std::memcpy(&depth, bytes + i * sizeof(float), sizeof(float));
            } else {
                std::uint16_t packed = 0;
                std::memcpy(&packed, bytes + i * sizeof(packed), sizeof(packed));
                depth = static_cast<float>(packed) / 65535.0f;
            }
            if (depth >= limit) ++open;
        }
        lens_open_ = static_cast<float>(open) / static_cast<float>(kLensProbe * kLensProbe);
    }
    const bool on = rain_on_lens_ && post_.rain_on_lens;
    if (!on || water_pass_.depthOf(camera_position_) > 0.0f) {  // (dentro del agua no hay gotas en la lente)
        lens_rain_ = 0.0f;
        return;
    }
    // Mirando al suelo la lente queda a resguardo; mirando al cielo le cae de lleno.
    const float facing = std::clamp(0.75f + 0.6f * lens_look_, 0.25f, 1.25f);
    const float target = std::sqrt(std::clamp(precipitation_.rain, 0.0f, 1.0f)) * lens_open_ * facing *
                         std::clamp(post_.rain_on_lens_amount, 0.0f, 2.0f);
    const float dt = std::clamp(frame_delta_seconds_, 0.0f, 0.1f);
    lens_rain_ += (target - lens_rain_) * (1.0f - std::exp(-dt / (target > lens_rain_ ? 1.5f : 4.0f)));
    if (target <= 0.0f && lens_rain_ < 0.01f) lens_rain_ = 0.0f;
}

void VulkanRenderer::recordRainMap(const vk::raii::CommandBuffer& cmd,
                                   std::uint32_t frame_index) {
    const bool voxels = !voxel_pass_.empty();
    // --- Dibujo: solo profundidad, con el pipeline de las sombras ---
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
    vk::ImageMemoryBarrier2 to_attachment{};
    to_attachment.srcStageMask = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eVertexShader;
    to_attachment.srcAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    to_attachment.dstStageMask = vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                 vk::PipelineStageFlagBits2::eLateFragmentTests;
    to_attachment.dstAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                                  vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    to_attachment.oldLayout = vk::ImageLayout::eUndefined;
    to_attachment.newLayout = compat::depthAttachmentLayout();
    to_attachment.image = *rain_map_.handle();
    to_attachment.subresourceRange = range;
    pipelineBarrier(cmd, to_attachment);

    vk::RenderingAttachmentInfo depth_attachment{};
    depth_attachment.imageView = *rain_map_.view();
    depth_attachment.imageLayout = compat::depthAttachmentLayout();
    depth_attachment.loadOp = vk::AttachmentLoadOp::eClear;
    depth_attachment.storeOp = vk::AttachmentStoreOp::eStore;
    depth_attachment.clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}};
    const vk::Extent2D extent{kRainMapSize, kRainMapSize};
    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.pDepthAttachment = &depth_attachment;
    compat::beginRendering(cmd, rendering_info);
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(kRainMapSize),
                                    static_cast<float>(kRainMapSize), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    recordActorShadows(cmd, frame_index, rain_view_projection_, {}, 0.0f, 0.0f, ShadowActors::Solid);
    // El suelo: una cueva por debajo de un monte esta seca. Medio metro mas hondo de
    // lo que esta, que su malla de lejos no es la de cerca y se taparia a si misma.
    {
        core::Mat4 lower = core::Mat4::identity();
        lower.m[3][1] = -0.6f;
        terrain_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], rain_view_projection_ * lower);
    }
    // Los bloques (con el recorte de hojas y plantas, como en las sombras).
    if (voxels) voxel_pass_.recordShadow(cmd, frame_index, skin_sets_[frame_index], rain_view_projection_);
    compat::endRendering(cmd);

    vk::ImageMemoryBarrier2 to_copy = to_attachment;
    to_copy.srcStageMask = vk::PipelineStageFlagBits2::eLateFragmentTests;
    to_copy.srcAccessMask = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    to_copy.dstStageMask = vk::PipelineStageFlagBits2::eCopy;
    to_copy.dstAccessMask = vk::AccessFlagBits2::eTransferRead;
    to_copy.oldLayout = compat::depthAttachmentLayout();
    to_copy.newLayout = vk::ImageLayout::eTransferSrcOptimal;
    pipelineBarrier(cmd, to_copy);
    recordLensProbe(cmd, frame_index);

    vk::ImageMemoryBarrier2 to_read = to_attachment;
    to_read.srcStageMask = vk::PipelineStageFlagBits2::eCopy;
    to_read.srcAccessMask = vk::AccessFlagBits2::eNone;
    to_read.dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eVertexShader;
    to_read.dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead;
    to_read.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
    to_read.newLayout = compat::depthReadOnlyLayout();
    pipelineBarrier(cmd, to_read);

    rain_map_due_ = false;
    if (!rain_map_ready_) {  // (despues se rehace sobre la marcha)
        std::cout << "[Vulkan] Mapa de lluvia listo: " << kRainMapSize << "^2 sobre " << 2.0f * rain_map_half_ << " m"
                  << (rain_map_follows_ ? " (sigue a la camara)" : "") << "\n";
    }
    rain_map_ready_ = true;
}

void VulkanRenderer::recordCloudPass(const vk::raii::CommandBuffer& cmd,
                                     std::uint32_t frame_index) {
    // Apagadas o sin cobertura no graba nada (la iluminacion no las lee).
    clouds_.record(cmd, frame_index, gbuffer_.depth());
}

void VulkanRenderer::recordCameraFxPass(const vk::raii::CommandBuffer& cmd) {
    const PostProcessSettings& p = post_;
    const bool blur = p.motion_blur && p.motion_blur_intensity > 0.0f && !capturing_;
    const bool dof = p.depth_of_field && !capturing_;
    if ((!blur && !dof) || drawModeNow() != SceneDrawMode::Lit) {
        return;
    }
    const VulkanImage& target = postSource();
    const vk::Extent2D extent = target.extent();

    GpuCameraFxPush push{};
    // Reproyeccion del cielo: del clip de este frame (sin jitter) al anterior.
    // La de TAA: al grabar, motion_view_projection_ y camera_view_projection_
    // ya son los dos los de este frame (la identidad: el cielo nunca se
    // emborronaba y lo que pasaba por delante quedaba con el borde nitido).
    push.reproject = taa_reproject_;
    push.params = Vec4{0.0f, std::clamp(p.motion_blur_intensity, 0.0f, 1.0f), std::clamp(p.motion_blur_max, 0.001f, 0.25f),
                       static_cast<float>(frame_count_ % 1024)};
    // Autoenfoque suave: la distancia que midio la GPU (dof_focus.comp) hace
    // un par de frames, seguida como el motor de una lente (no salta).
    float focus = std::max(p.dof_focus_distance, 0.05f);
    if (dof && p.dof_auto_focus) {
        if (!isolated()) recordDofFocusMeasure(cmd, current_frame_);
        focus = isolated() && dof_focus_current_ > 0.0f ? dof_focus_current_ : smoothedDofFocus();
    } else {
        dof_focus_current_ = -1.0f;  // al volver al autoenfoque empieza donde este
    }
    push.dof = Vec4{focus, std::max(p.dof_aperture, 0.5f),
                    std::clamp(p.dof_focal_length, 5.0f, 600.0f), kDofWidest};
    push.camera = Vec4{camera_projection_.m[3][2], camera_projection_.m[2][2],
                       static_cast<float>(extent.width) / static_cast<float>(std::max(extent.height, 1u)),
                       1.0f / static_cast<float>(std::max(extent.height, 1u))};
    // zw: muestras de la profundidad de campo y del motion blur (palanca
    // CameraFx del presupuesto: 64/24, 32/12). La constante ya ocupa los 128
    // bytes garantizados: van en lo que estaba libre.
    push.projection_w = Vec4{camera_projection_.m[2][3], camera_projection_.m[3][3],
                             static_cast<float>(std::clamp(p.dof_samples, 1, 64)),
                             static_cast<float>(std::clamp(p.motion_blur_samples, 1, 24))};

    const auto run = [&](float mode) {
        // Copia de lo que hay (la lee el shader) y se dibuja encima.
        pipelineBarrier(cmd, {colorBarrier(*target.handle(), vk::ImageLayout::eColorAttachmentOptimal,
                                           vk::ImageLayout::eTransferSrcOptimal,
                                           vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                           vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eCopy,
                                           vk::AccessFlagBits2::eTransferRead),
                              colorBarrier(*camera_fx_source_.handle(), vk::ImageLayout::eUndefined,
                                           vk::ImageLayout::eTransferDstOptimal,
                                           vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eCopy,
                                           vk::AccessFlagBits2::eTransferWrite)});
        vk::ImageCopy region{};
        region.srcSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.dstSubresource = region.srcSubresource;
        region.extent = vk::Extent3D{extent.width, extent.height, 1};
        cmd.copyImage(*target.handle(), vk::ImageLayout::eTransferSrcOptimal, *camera_fx_source_.handle(),
                      vk::ImageLayout::eTransferDstOptimal, region);
        pipelineBarrier(cmd, {colorBarrier(*target.handle(), vk::ImageLayout::eTransferSrcOptimal,
                                           vk::ImageLayout::eColorAttachmentOptimal, vk::PipelineStageFlagBits2::eCopy,
                                           vk::AccessFlagBits2::eTransferRead,
                                           vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                           vk::AccessFlagBits2::eColorAttachmentWrite),
                              colorBarrier(*camera_fx_source_.handle(), vk::ImageLayout::eTransferDstOptimal,
                                           vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eCopy,
                                           vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                                           vk::AccessFlagBits2::eShaderSampledRead)});
        push.params.x = mode;
        drawFullscreen(cmd, camera_fx_pass_, &camera_fx_sets_[0], target, &push);
    };
    if (dof) {
        pipelineBarrier(cmd, discardToAttachment(*dof_tiles_.handle()));
        drawFullscreen(cmd, dof_tiles_pass_, &dof_tiles_sets_[0], dof_tiles_, &push);
        pipelineBarrier(cmd, writtenToSampled(*dof_tiles_.handle()));
        dof_tiles_ready_ = true;
    } else if (!dof_tiles_ready_) {
        // Solo motion blur: no se lee, pero su descriptor la tiene que ver como textura.
        pipelineBarrier(cmd, colorBarrier(*dof_tiles_.handle(), vk::ImageLayout::eUndefined,
                                          vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eTopOfPipe,
                                          vk::AccessFlagBits2::eNone, vk::PipelineStageFlagBits2::eFragmentShader,
                                          vk::AccessFlagBits2::eShaderSampledRead));
        dof_tiles_ready_ = true;
    }
    // Primero el desenfoque de la lente y despues el del movimiento (como
    // una camara: el rastro es de la imagen ya desenfocada).
    if (dof) run(0.0f);
    if (blur) run(1.0f);
}

void VulkanRenderer::recordLightShaftPass(const vk::raii::CommandBuffer& cmd) {
    // Apagados, de noche o con el sol fuera de la vista (intensidad 0) no
    // hay nada que dibujar: la composicion no los lee (settings.tone.x = 0).
    // Antes se dibujaba igual una imagen negra cada frame.
    light_shafts_drawn_ = light_shaft_push_.intensity > 0.0f;
    if (!light_shafts_drawn_) {
        if (!light_shafts_ready_) {
            // Recien creada: a textura una vez, para el descriptor.
            pipelineBarrier(cmd, colorBarrier(*light_shafts_.handle(), vk::ImageLayout::eUndefined,
                                              vk::ImageLayout::eShaderReadOnlyOptimal,
                                              vk::PipelineStageFlagBits2::eTopOfPipe, vk::AccessFlagBits2::eNone,
                                              vk::PipelineStageFlagBits2::eFragmentShader,
                                              vk::AccessFlagBits2::eShaderSampledRead));
            light_shafts_ready_ = true;
        }
        return;
    }
    light_shafts_ready_ = true;
    pipelineBarrier(cmd, discardToAttachment(*light_shafts_.handle()));
    drawFullscreen(cmd, light_shaft_pass_, &light_shaft_sets_[0], light_shafts_,
                   &light_shaft_push_);
    pipelineBarrier(cmd, writtenToSampled(*light_shafts_.handle()));
}

void VulkanRenderer::recordAutoExposurePass(const vk::raii::CommandBuffer& cmd) {
    recordAutoExposurePass(cmd, histogram_sets_[0], postSource().extent());
}

void VulkanRenderer::recordAutoExposurePass(const vk::raii::CommandBuffer& cmd, const vk::raii::DescriptorSet& histogram_set,
                                            vk::Extent2D extent) {
    // El frame anterior vacio el histograma y leyo/copio la exposicion: hay
    // que esperar a que acabe antes de volver a escribirlos.
    memoryBarrier(cmd,
                  vk::PipelineStageFlagBits2::eComputeShader |
                      vk::PipelineStageFlagBits2::eFragmentShader |
                      vk::PipelineStageFlagBits2::eTransfer,
                  vk::AccessFlagBits2::eShaderStorageWrite |
                      vk::AccessFlagBits2::eShaderStorageRead |
                      vk::AccessFlagBits2::eTransferRead,
                  vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderStorageRead |
                      vk::AccessFlagBits2::eShaderStorageWrite);

    // --- 1) Histograma ---
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *histogram_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *histogram_pass_.layout(), 0,
                           *histogram_set, nullptr);
    cmd.dispatch((extent.width + 15) / 16, (extent.height + 15) / 16, 1);

    // Segundo ojo en VR: su histograma se queda acumulado para el promedio
    // del primer ojo del frame siguiente (la composicion de este ojo usa la
    // misma exposicion que el primero). La barrera del principio del pase
    // siguiente lo hace visible.
    if (xrSecondEye()) return;

    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderStorageWrite,
                  vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderStorageRead |
                      vk::AccessFlagBits2::eShaderStorageWrite);

    // --- 2) Promedio entre percentiles y adaptacion ---
    GpuExposurePush push{};
    // Un frame muy largo (carga, ventana arrastrada) no debe saltar la
    // adaptacion de golpe.
    push.delta_seconds = std::min(std::max(frame_delta_seconds_, 0.0f), 0.1f);
    // Corte de camara / cambio de vista: sin transicion desde la anterior.
    push.reset = exposure_reset_pending_ ? 1.0f : 0.0f;
    exposure_reset_pending_ = false;
    push.min_log_exposure = std::min(post_.min_ev, post_.max_ev);
    push.max_log_exposure = std::max(post_.min_ev, post_.max_ev);
    push.speed_up = std::max(post_.adaptation_speed_up, 0.01f);
    push.speed_down = std::max(post_.adaptation_speed_down, 0.01f);
    // La rodilla nocturna solo de noche (con la luz del dia de este frame).
    push.night = std::clamp(1.0f - last_daylight_, 0.0f, 1.0f);
    // Adaptacion parcial del ojo (Luz fisica del post-procesado).
    push.adaptation = std::isfinite(post_.exposure_adaptation) ? std::clamp(post_.exposure_adaptation, 0.0f, 1.0f)
                                                               : 1.0f;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *exposure_average_pass_.pipeline());
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *exposure_average_pass_.layout(), 0,
                           *exposure_average_sets_[0], nullptr);
    cmd.pushConstants<GpuExposurePush>(*exposure_average_pass_.layout(),
                                       vk::ShaderStageFlagBits::eCompute, 0, push);
    cmd.dispatch(1, 1, 1);

    // La composicion la lee y se copia para mostrarla en la CPU.
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eComputeShader,
                  vk::AccessFlagBits2::eShaderStorageWrite,
                  vk::PipelineStageFlagBits2::eFragmentShader |
                      vk::PipelineStageFlagBits2::eTransfer,
                  vk::AccessFlagBits2::eShaderStorageRead | vk::AccessFlagBits2::eTransferRead);
}

void VulkanRenderer::recordCompositePass(const vk::raii::CommandBuffer& cmd,
                                         std::uint32_t frame_index) {
    recordCompositeTo(cmd, frame_index, ldr_color_, composite_sets_[frame_index]);
}

void VulkanRenderer::recordCompositeTo(const vk::raii::CommandBuffer& cmd, std::uint32_t frame_index,
                                       const VulkanImage& target, const vk::raii::DescriptorSet& set) {
    pipelineBarrier(cmd, discardToAttachment(*target.handle()));

    // Ajustes del frame (PostProcessSettings -> GpuCompositeSettings).
    const PostProcessSettings& p = post_;
    const vk::Extent2D screen = target.extent();
    GpuCompositeSettings settings{};
    settings.exposure = Vec4{exposure_ * p.manual_exposure, p.bloom ? p.bloom_intensity : 0.0f,
                             p.auto_exposure ? 1.0f : 0.0f, p.exposure_compensation};
    settings.tone = Vec4{p.light_shafts && light_shafts_drawn_ ? 0.6f * p.light_shaft_intensity : 0.0f,
                         static_cast<float>(static_cast<std::int32_t>(p.tonemapper)),
                         p.saturation, p.contrast};
    settings.look = Vec4{p.vibrance, p.vignette ? p.vignette_intensity : 0.0f,
                         p.vignette_smoothness, p.chromatic_aberration};
    settings.film = Vec4{p.film_grain, static_cast<float>(frame_count_ % 4096),
                         1.0f / static_cast<float>(std::max(screen.width, 1u)),
                         1.0f / static_cast<float>(std::max(screen.height, 1u))};
    settings.white_balance = toVec4(whiteBalanceLms(p.temperature, p.tint), 0.0f);
    // w: filtro de daltonismo (modo, fuerza, corregir).
    settings.color_filter = toVec4(p.color_filter, static_cast<float>(std::clamp(accessibility_.colorblind_mode, 0, 4)));
    settings.lift = toVec4(p.lift, std::clamp(accessibility_.colorblind_strength, 0.0f, 1.0f));
    settings.gamma = toVec4(p.gamma, accessibility_.colorblind_correct ? 1.0f : 0.0f);
    settings.gain = toVec4(p.gain, 0.0f);
    settings.vignette_color = toVec4(p.vignette_color, 0.0f);
    settings.bloom_tint = toVec4(p.bloom_tint, 0.0f);
    settings.lens = Vec4{std::clamp(p.lens_distortion, -1.0f, 1.0f), std::max(p.lens_flare, 0.0f), sun_screen_uv_.x,
                         sun_screen_uv_.y};
    // Vision nocturna: con exposicion manual, la adaptacion del ojo sale de la
    // luz del dia (la auto-exposicion la mide en la GPU).
    settings.flare = Vec4{sun_screen_weight_,
                          static_cast<float>(screen.width) / static_cast<float>(std::max(screen.height, 1u)),
                          std::clamp(p.night_vision, 0.0f, 1.0f), 0.01f + 0.3f * last_daylight_};
    settings.rain = Vec4{secondary_view_ || capturing_ || xr_eye_target_ >= 0 ? 0.0f : lens_rain_, std::fmod(weather_time_, 3600.0f), 0.0f, 0.0f};
    fillColorLutSettings(settings, frame_index);
    composite_buffers_[frame_index].write(&settings, sizeof(settings));

    drawFullscreen<GpuBloomPush>(cmd, composite_pass_, &set, target, nullptr);

    pipelineBarrier(cmd, writtenToSampled(*target.handle()));
    recordHdrGain(cmd, set);  // salida HDR: mapa de ganancia (VulkanRendererOutput.cpp)

    // Copia de la exposicion para el titulo de la ventana.
    vk::BufferCopy region{};
    region.size = sizeof(GpuExposureState);
    cmd.copyBuffer(*exposure_buffer_.handle(), *exposure_readback_[frame_index].handle(), region);
    memoryBarrier(cmd, vk::PipelineStageFlagBits2::eTransfer,
                  vk::AccessFlagBits2::eTransferWrite, vk::PipelineStageFlagBits2::eHost,
                  vk::AccessFlagBits2::eHostRead);
}

// Constantes del FXAA y la nitidez (recordPostProcessPass y la salida HDR).
GpuPostProcessPush VulkanRenderer::postProcessPush() const {
    GpuPostProcessPush push{};
    // (FXAA mira pixeles de la imagen de origen: la de salida de la escena.)
    const vk::Extent2D source = ldr_color_.extent();
    push.inverse_resolution = core::Vec2{1.0f / static_cast<float>(std::max(source.width, 1u)),
                                         1.0f / static_cast<float>(std::max(source.height, 1u))};
    // Con un escalador temporal (TAA, FSR 3, DLSS) la imagen ya llega sin
    // dientes de sierra: el FXAA encima solo la emborronaba (bordes de 1-2 px
    // mas blandos: pestanas, mechones, filos de las armas). Con FSR 1 o sin
    // escalador sigue. CRAMION_FXAA_TAA=1: tambien con TAA, como antes (A/B).
    const Upscaler upscaler = activeUpscaler();
    static const bool fxaa_after_taa = [] {
        const char* v = std::getenv("CRAMION_FXAA_TAA");
        return v != nullptr && std::strcmp(v, "1") == 0;
    }();
    const bool temporal = upscaler == Upscaler::Taa || upscaler == Upscaler::Fsr3 || upscaler == Upscaler::Dlss;
    // (PSX: sus pixeles son nitidos a proposito.)
    push.enabled = post_.fxaa && !psx() && (!temporal || fxaa_after_taa) ? 1.0f : 0.0f;
    push.sharpen = psx() ? 0.0f : std::clamp(post_.sharpen, 0.0f, 1.0f);
    return push;
}

void VulkanRenderer::recordPostProcessPass(const vk::raii::CommandBuffer& cmd,
                                           std::uint32_t image_index) {
    // Salida HDR: escena y UI a imagenes aparte y hdr_output.frag a la
    // swapchain (VulkanRendererOutput.cpp).
    if (hdrOutputReady()) {
        recordHdrPostProcess(cmd, image_index);
        return;
    }
    const vk::Extent2D extent = swapchain_.extent();

    // --- La imagen de la swapchain pasa a destino ---
    // (la imagen compuesta ya quedo como textura en recordCompositePass).
    // Origen = la etapa donde espera image_available (wait_stage de drawFrame):
    // asi la transicion va despues de que el motor de presentacion la suelte.
    pipelineBarrier(cmd, colorBarrier(swapchain_.images()[image_index],
                                      vk::ImageLayout::eUndefined,
                                      vk::ImageLayout::eColorAttachmentOptimal,
                                      vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                      vk::AccessFlagBits2::eNone,
                                      vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                      vk::AccessFlagBits2::eColorAttachmentWrite));

    vk::RenderingAttachmentInfo color_attachment{};
    color_attachment.imageView = *swapchain_.imageViews()[image_index];
    color_attachment.imageLayout = vk::ImageLayout::eColorAttachmentOptimal;
    color_attachment.loadOp = vk::AttachmentLoadOp::eDontCare;
    color_attachment.storeOp = vk::AttachmentStoreOp::eStore;

    vk::RenderingInfo rendering_info{};
    rendering_info.renderArea = vk::Rect2D{vk::Offset2D{0, 0}, extent};
    rendering_info.layerCount = 1;
    rendering_info.setColorAttachments(color_attachment);

    compat::beginRendering(cmd, rendering_info);

    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *post_process_pass_.pipeline());
    cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                    static_cast<float>(extent.height), 0.0f, 1.0f});
    cmd.setScissor(0, vk::Rect2D{vk::Offset2D{0, 0}, extent});
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *post_process_pass_.layout(), 0,
                           *post_process_sets_[current_frame_], nullptr);

    const GpuPostProcessPush push = postProcessPush();
    cmd.pushConstants<GpuPostProcessPush>(*post_process_pass_.layout(),
                                          vk::ShaderStageFlagBits::eFragment, 0, push);

    cmd.draw(3, 1, 0, 0);

    // Lo que dibuje la herramienta (el editor) va encima, en el mismo pase.
    if (overlay_) {
        overlay_(*cmd);
    }

    compat::endRendering(cmd);

    // --- La imagen queda lista para presentarse ---
    vk::ImageMemoryBarrier2 present_barrier = colorBarrier(
        swapchain_.images()[image_index], vk::ImageLayout::eColorAttachmentOptimal,
        vk::ImageLayout::ePresentSrcKHR, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eBottomOfPipe,
        vk::AccessFlagBits2::eNone);

    vk::DependencyInfo present_dependency{};
    present_dependency.setImageMemoryBarriers(present_barrier);
    compat::pipelineBarrier(cmd, present_dependency);
}

bool VulkanRenderer::applyPendingResize() {
    watchPsxResolution();
    // VR: con el casco en marcha la escena va a la resolucion de su ojo (la
    // de la ventana, estirada, se veia borrosa); al soltarlo, la de la vista.
    if (initialized_) {
        const VkExtent2D eye = xr_.running() ? xr_.eyeExtent() : VkExtent2D{0, 0};
        const vk::Extent2D wanted{std::min(eye.width, 8192u), std::min(eye.height, 8192u)};
        if (wanted != xr_output_extent_) {
            xr_output_extent_ = wanted;
            targets_dirty_ = true;
        }
        // El casco tiene que ir a su frecuencia (72-120 Hz): si no llega, el
        // runtime repite frames y al mover la cabeza todo tiembla. El
        // presupuesto adaptativo (si el usuario lo tiene puesto: antes se
        // forzaba aunque lo apagara) va con los Hz del casco (se mide el
        // frame entero: los dos ojos). En el casco la resolucion es lo que mas
        // se nota: como poco 0.87 por ojo (nivel 1; antes bajaba al 50 %, y
        // una GPU de gama baja ya empezaba en 67 %); antes baja GI, reflejos,
        // volumetrica, sombras y LODs.
        if (xr_.running()) {
            updateRenderScaleStart();  // en VR, el del perfil (no cambia nada si ya lo es)
            budget_.setLevelCap(Lever::RenderScale, 1);
            budget_.setEnabled(user_graphics_.adaptive);
            budget_.setTargetFps(xr_.displayHz());
            xr_budget_applied_ = true;
            applyEffectiveGraphics();  // estereo: TAA por ojo en vez de FSR 3 / DLSS
        } else if (xr_budget_applied_) {
            xr_budget_applied_ = false;
            updateRenderScaleStart();  // otra vez el del preset de escritorio
            budget_.setLevelCap(Lever::RenderScale, 255);
            budget_.setEnabled(user_graphics_.adaptive);
            budget_.setTargetFps(desktopTargetFps());
            applyEffectiveGraphics();
        }
    }
    if (!initialized_ || (!framebuffer_resized_ && !settings_dirty_ && !targets_dirty_ && swapchain_.isValid())) {
        return false;
    }
    if (!framebuffer_resized_ && !settings_dirty_ && swapchain_.isValid()) {
        recreateRenderTargets();  // solo otro tamano de vista
        return true;
    }
    const bool only_presentation = !framebuffer_resized_ && !targets_dirty_ && !shadow_map_dirty_;
    settings_dirty_ = false;
    targets_dirty_ = false;
    recreateSwapchain(only_presentation);
    return true;
}

VulkanRenderer::NativeHandles VulkanRenderer::nativeHandles() const {
    NativeHandles handles{};
    handles.instance = *instance_.handle();
    handles.physical_device = *device_.physicalDevice();
    handles.device = *device_.handle();
    handles.queue_family = device_.queueFamilies().graphics;
    handles.queue = *device_.graphicsQueue();
    // El de la UI: en HDR la UI se dibuja en una imagen SDR aparte.
    handles.swapchain_format = static_cast<VkFormat>(swapchain_.uiFormat());
    handles.image_count = std::max(2u, swapchain_.imageCount());  // 0 si arranco minimizado
    handles.api_version = instance_.apiVersion();
    return handles;
}

void VulkanRenderer::waitIdle() const {
    if (initialized_) {
        device_.waitIdle();
    }
}

void VulkanRenderer::waitFramesInFlight() const {
    if (!initialized_) return;
    // Las fences nacen senaladas y fuera de drawFrame ninguna esta reseteada
    // sin su envio: esperar a todas es esperar a los frames enviados.
    for (const vk::raii::Fence& fence : in_flight_fences_) device_.waitFence(*fence, "frames en vuelo");
}

bool VulkanRenderer::readSceneImage(asset::ImageRgba8& image) {
    image = asset::ImageRgba8{};
    if (!initialized_ || !ldr_color_.isValid()) return false;
    device_.waitIdle();
    const vk::Extent2D extent = ldr_color_.extent();
    const vk::DeviceSize size = static_cast<vk::DeviceSize>(extent.width) * extent.height * 4;
    VulkanBuffer staging;
    staging.create(device_, size, vk::BufferUsageFlagBits::eTransferDst,
                   vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    constexpr vk::ImageLayout kRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    device_.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
        pipelineBarrier(cmd, colorBarrier(*ldr_color_.handle(), kRead, vk::ImageLayout::eTransferSrcOptimal,
                                          vk::PipelineStageFlagBits2::eAllCommands, vk::AccessFlagBits2::eMemoryWrite,
                                          vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead));
        vk::BufferImageCopy region{};
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        region.imageExtent = vk::Extent3D{extent.width, extent.height, 1};
        cmd.copyImageToBuffer(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, *staging.handle(), region);
        pipelineBarrier(cmd, colorBarrier(*ldr_color_.handle(), vk::ImageLayout::eTransferSrcOptimal, kRead,
                                          vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferRead,
                                          vk::PipelineStageFlagBits2::eFragmentShader,
                                          vk::AccessFlagBits2::eShaderSampledRead));
    });
    const auto* pixels = static_cast<const std::uint8_t*>(staging.mapped());
    if (pixels == nullptr) return false;
    image.width = extent.width;
    image.height = extent.height;
    image.pixels.assign(pixels, pixels + size);  // kLdrFormat ya es RGBA8
    for (std::size_t i = 3; i < image.pixels.size(); i += 4) image.pixels[i] = 255;
    staging.destroy();
    return true;
}

}  // namespace cramion::gfx
