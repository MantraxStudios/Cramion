// Banco de pruebas del render sin ventana visible (no molesta al editor):
// dibuja una escena de prueba con la camara quieta y mide
//
//   - el tiempo de GPU de cada pasada (media de los frames medidos) y el de
//     CPU por frame,
//   - el ruido temporal: con nada moviendose, cuanto cambia cada pixel de un
//     frame al siguiente (diferencia media en 8 bits, percentil 99 y % de
//     pixeles que cambian mas de 2/255). Es el "hormigueo": sin ruido, una
//     imagen quieta no cambia.
//
//   cramion_render_bench [--width W] [--height H] [--frames N] [--warmup N]
//                        [--rt 0|1] [--upscaler off|taa|fsr1|fsr3|dlss] [--scale S]
//                        [--quality native|quality|balanced|performance|ultra]
//                        [--budget-level N]
//                        [--adaptive 0|1] [--preset low|medium|high|ultra]
//                        [--noise-frames K] [--model archivo] [--out carpeta]
//                        [--compat] [--no-validation] [--move] [--lite]
//                        [--demo bistro|bistro-interior|san-miguel|sibenik|sportscar]
//                        [--assets carpeta] [--clouds] [--volumetric 0|1]
//                        [--bc-test] [--orbit] [--animated archivo]
//                        [--shadow-res N] [--tier low|medium|high|ultra]
//                        [--freeze-budget] [--sky] [--cloud-steps N] [--rt-check]
//                        [--lod-zoom [--skinned]]
//                        [--ptrt] [--pt] [--bounces N] [--sun-angle grados]
//                        [--camera x,y,z,tx,ty,tz]
//
// --ptrt enciende el path tracing en tiempo real (DLSS Ray Reconstruction en
// vez de DLSS; "Path tracing:" dice si esta en marcha o por que no) y --pt el de
// referencia, que acumula: la misma escena con los dos, para compararlos (con
// --warmup de sobra para que la referencia limpie). --bounces, los rebotes de
// los dos; --sun-angle, el diametro del sol. Codigo 6 si se pide --ptrt y no
// esta en marcha.
//
// --lod-zoom prueba los cambios de LOD al alejarse y acercarse a un modelo:
// la camara se aleja de una esfera densa (LODs automaticos) y vuelve, y
// despues va y viene deprisa alrededor de la distancia de un cambio de nivel
// (los fundidos vuelven atras a medias), a 60 FPS, sin LODs y con ellos, y
// cuenta en cada frame los huecos (pixeles del interior de la silueta sin LODs
// que con LODs no son del modelo). Codigo 5 si algun frame tiene mas del 2 %
// (el modelo parpadea al cambiar de nivel).
// Con --skinned la esfera es un personaje (dos huesos): el camino de los
// animados (drawCpuActors) en vez de los lotes de la GPU.
//
// --rt-check prueba lo que usa la camara propia del MCP en el editor
// (screenshot): dibuja la escena desde otra camara en una Render Texture,
// la lee a la CPU (readRenderTexture) y comprueba que tiene imagen y que el
// frame siguiente de la pantalla sale igual. Codigo 3 si falla.
//
// --sky apunta la camara al cielo (unos 27 grados hacia arriba) y
// --cloud-steps fija los pasos por rayo de las nubes (8-128): con --clouds,
// --adaptive 0 y el ruido temporal, para medir si las nubes tiemblan.
//
// --upscaler fsr3|dlss usa el escalador del fabricante (si la GPU no lo
// tiene, el motor escala con TAA y lo dice "Escalador:"); --quality elige su
// modo (native = DLAA / FSR Native AA; sin --quality ni --scale, native).
// --budget-level N fija la palanca de resolucion del presupuesto adaptativo
// (0 = 100 %, 1 = 87 %, 2 = 77 %, 3 = 67 %, 4 = 58 %, 5 = 50 % de la del
// modo), congelada: lo que pasa cuando el presupuesto baja la resolucion
// interna con un escalador puesto. Al final se mide la imagen final
// ("Imagen final: luminancia media"); codigo 4 si sale negra.
//
// --freeze-budget deja el presupuesto adaptativo en los niveles con los que
// arranca el perfil (con --adaptive 1 --tier low: lo que ve un PC de gama
// baja al empezar), sin que suba o baje nada durante la medida.
//
// --orbit gira la camara alrededor de su objetivo durante todo el banco (como
// al jugar: las cascadas de sombra cambian de encuadre cada frame).
// --animated pone un personaje animado (p. ej. assets/Reaction.fbx) delante
// de la camara: sombras con actores animados (cache de lo estatico).
//
// Con --bc-test no dibuja nada: compara la descompresion por CPU de las
// texturas BC (la de los moviles sin BC, asset::decodeBlockCompressed) con
// la de la GPU, con bloques al azar de todos los modos.
//
// Con --demo carga un escenario de demostracion (los de cramion.exe) en vez
// de la escena de prueba: para medir el coste de cada pasada en algo real.
//
// Escena: suelo satinado, una esfera de pocos poligonos (borde de la sombra
// facetado), una esfera de metal pulido, una pared, columnas, el casco de
// glTF si esta, el sol y dos luces locales con bombilla grande (penumbra de
// las sombras por rayos). Codigo 0 si termina sin excepciones.

#include <CramionDM/Input.h>
#include <CramionDM/Window.h>
#include <CramionFX/asset/Dds.h>
#include <CramionFX/asset/ImageFile.h>
#include <CramionFX/asset/Model.h>
#include <CramionFX/scene/Scene.h>
#include <CramionFX/vk/VulkanRenderer.h>

#include "../../src/DemoScenes.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

using namespace cramion;

namespace {

constexpr float kPi = 3.14159265358979323846f;

struct Options {
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    int frames = 120;
    int warmup = 90;
    int noise_frames = 16;
    int rt = -1;  // -1 = el de la GPU
    std::string upscaler = "off";
    float scale = 1.0f;
    std::string quality;    // --quality: modo del escalador (vacio = --scale)
    int budget_level = -1;  // --budget-level: palanca RenderScale fija (-1 = la del presupuesto)
    bool adaptive = false;
    std::string preset;
    std::filesystem::path model = "assets/DamagedHelmet.glb";
    std::filesystem::path out;
    bool validation = true;
    bool compat = false;
    // La luz puntual y la camara se mueven durante las capturas (estelas del
    // filtro temporal: el ruido no se mide, se guarda el ultimo frame).
    bool move = false;
    std::string demo;
    std::filesystem::path assets;
    bool clouds = false;
    int volumetric = -1;  // -1 = lo que traiga
    int lite = -1;        // iluminacion ligera (-1 = la del presupuesto)
    bool bc_test = false;
    bool orbit = false;
    std::filesystem::path animated;
    int shadow_res = 0;  // 0 = la del perfil de hardware
    std::string tier;    // perfil forzado (CRAMION_HARDWARE_TIER)
    bool freeze_budget = false;
    // --far: escena larga (suelo de 300 m con columnas y cajas hasta 140 m) y
    // la niebla del Overthrow Arena: para ver las sombras de contacto y la luz
    // volumetrica lejos (fundidos por distancia, cortes entre cascadas).
    bool far_scene = false;
    float hour = 15.5f;  // --hour: hora del dia (sol bajo = sombras largas)
    // --flashlight: un foco en la camara mirando al fondo (una linterna). Con
    // --far y la volumetrica, lo del fondo no debe llenarse de niebla gris.
    bool flashlight = false;
    float flashlight_range = 25.0f;  // --flashlight-range
    float fog_density = -1.0f;  // --fog-density: polvo de la volumetrica (-1 = el de la escena)
    int volumetric_steps = 0;   // --volumetric-steps: rebanadas del aire (32 = 96, 16 = 64, 8 = 40; 0 = las del preset)
    bool sky = false;           // --sky: la camara mira al cielo
    bool rt_check = false;      // --rt-check: Render Texture leida a la CPU (camara del MCP)
    int cloud_steps = 0;        // --cloud-steps: pasos por rayo de las nubes (0 = los del preset)
    bool lod_zoom = false;      // --lod-zoom: alejarse y acercarse a un modelo sin huecos al cambiar de LOD
    bool skinned = false;       // --skinned: con --lod-zoom, la esfera es un personaje (dos huesos)
    bool ptrt = false;          // --ptrt: path tracing en tiempo real
    bool pt = false;            // --pt: path tracing de referencia (acumula)
    int bounces = 0;            // --bounces (0 = los del motor)
    float sun_angle = 0.0f;     // --sun-angle: grados (0 = el del motor)
    bool has_camera = false;    // --camera: posicion y objetivo
    float camera[6] = {};
};

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--width") o.width = static_cast<std::uint32_t>(std::max(64, std::atoi(next().c_str())));
        else if (a == "--height") o.height = static_cast<std::uint32_t>(std::max(64, std::atoi(next().c_str())));
        else if (a == "--frames") o.frames = std::max(1, std::atoi(next().c_str()));
        else if (a == "--warmup") o.warmup = std::max(0, std::atoi(next().c_str()));
        else if (a == "--noise-frames") o.noise_frames = std::max(0, std::atoi(next().c_str()));
        else if (a == "--rt") o.rt = std::atoi(next().c_str());
        else if (a == "--upscaler") o.upscaler = next();
        else if (a == "--scale") o.scale = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--quality") o.quality = next();
        else if (a == "--budget-level") o.budget_level = std::clamp(std::atoi(next().c_str()), 0, 5);
        else if (a == "--adaptive") o.adaptive = std::atoi(next().c_str()) != 0;
        else if (a == "--preset") o.preset = next();
        else if (a == "--model") o.model = next();
        else if (a == "--out") o.out = next();
        else if (a == "--no-validation") o.validation = false;
        else if (a == "--compat") o.compat = true;
        else if (a == "--move") o.move = true;
        else if (a == "--demo") o.demo = next();
        else if (a == "--assets") o.assets = next();
        else if (a == "--clouds") o.clouds = true;
        else if (a == "--volumetric") o.volumetric = std::atoi(next().c_str());
        else if (a == "--lite") o.lite = 1;
        else if (a == "--bc-test") o.bc_test = true;
        else if (a == "--orbit") o.orbit = true;
        else if (a == "--animated") o.animated = next();
        else if (a == "--shadow-res") o.shadow_res = std::atoi(next().c_str());
        else if (a == "--tier") o.tier = next();
        else if (a == "--freeze-budget") o.freeze_budget = true;
        else if (a == "--far") o.far_scene = true;
        else if (a == "--hour") o.hour = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--flashlight") o.flashlight = true;
        else if (a == "--flashlight-range") {
            o.flashlight = true;
            o.flashlight_range = std::max(0.5f, static_cast<float>(std::atof(next().c_str())));
        }
        else if (a == "--fog-density") o.fog_density = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--volumetric-steps") o.volumetric_steps = std::atoi(next().c_str());
        else if (a == "--sky") o.sky = true;
        else if (a == "--rt-check") o.rt_check = true;
        else if (a == "--cloud-steps") o.cloud_steps = std::atoi(next().c_str());
        else if (a == "--lod-zoom") o.lod_zoom = true;
        else if (a == "--skinned") o.skinned = true;
        else if (a == "--ptrt") o.ptrt = true;
        else if (a == "--pt") o.pt = true;
        else if (a == "--bounces") o.bounces = std::clamp(std::atoi(next().c_str()), 1, 16);
        else if (a == "--sun-angle") o.sun_angle = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--camera") {
            o.has_camera = std::sscanf(next().c_str(), "%f,%f,%f,%f,%f,%f", &o.camera[0], &o.camera[1], &o.camera[2],
                                       &o.camera[3], &o.camera[4], &o.camera[5]) == 6;
        }
        else std::cerr << "Opcion desconocida: " << a << "\n";
    }
    return o;
}

// --- Mallas de la escena de prueba ---
struct MeshBuilder {
    asset::ModelData model;

    std::uint32_t vertex(const core::Vec3& position, const core::Vec3& normal, const core::Vec2& uv) {
        asset::SkinnedVertex v{};
        v.position = position;
        v.normal = core::normalize(normal);
        v.uv = uv;
        // Tangente cualquiera perpendicular a la normal (sin normal map).
        const core::Vec3 helper = std::abs(v.normal.y) < 0.99f ? core::Vec3{0.0f, 1.0f, 0.0f} : core::Vec3{1.0f, 0.0f, 0.0f};
        const core::Vec3 t = core::normalize(core::cross(helper, v.normal));
        v.tangent = core::Vec4{t.x, t.y, t.z, 1.0f};
        v.joints[0] = 0;
        v.weights[0] = 1.0f;
        model.vertices.push_back(v);
        return static_cast<std::uint32_t>(model.vertices.size() - 1);
    }
    void quad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
        for (const std::uint32_t i : {a, b, c, a, c, d}) model.indices.push_back(i);
    }
    asset::ModelData finish(const std::string& name, const core::Vec4& color, float roughness, float metallic) {
        model.name = name;
        model.nodes.push_back(asset::Node{name, -1, core::Mat4::identity()});
        model.bones.push_back(asset::Bone{name, 0, core::Mat4::identity()});
        asset::MaterialData material{};
        material.name = name;
        material.base_color = color;
        material.roughness = roughness;
        material.metallic = metallic;
        model.materials.push_back(material);
        asset::SubMesh submesh{};
        submesh.index_count = static_cast<std::uint32_t>(model.indices.size());
        submesh.node = 0;
        model.submeshes.push_back(submesh);
        asset::computeSubmeshBounds(model);
        return std::move(model);
    }
};

asset::ModelData box(const core::Vec3& half, const core::Vec4& color, float roughness, float metallic,
                     const std::string& name) {
    MeshBuilder b;
    const core::Vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const core::Vec3& n : normals) {
        const core::Vec3 up = std::abs(n.y) > 0.5f ? core::Vec3{0.0f, 0.0f, n.y > 0.0f ? -1.0f : 1.0f}
                                                   : core::Vec3{0.0f, 1.0f, 0.0f};
        const core::Vec3 u = core::cross(up, n);
        const core::Vec3 v = core::cross(n, u);
        const auto corner = [&](float su, float sv) {
            const core::Vec3 p = n + u * su + v * sv;
            return core::Vec3{p.x * half.x, p.y * half.y, p.z * half.z};
        };
        const std::uint32_t a0 = b.vertex(corner(-1, -1), n, {0.0f, 1.0f});
        const std::uint32_t a1 = b.vertex(corner(1, -1), n, {1.0f, 1.0f});
        const std::uint32_t a2 = b.vertex(corner(1, 1), n, {1.0f, 0.0f});
        const std::uint32_t a3 = b.vertex(corner(-1, 1), n, {0.0f, 0.0f});
        b.quad(a0, a1, a2, a3);
    }
    return b.finish(name, color, roughness, metallic);
}

asset::ModelData sphere(float radius, int segments, int rings, const core::Vec4& color, float roughness, float metallic,
                        const std::string& name) {
    MeshBuilder b;
    for (int r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float theta = v * kPi;
        for (int s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float phi = u * 2.0f * kPi;
            const core::Vec3 n{std::sin(theta) * std::cos(phi), std::cos(theta), -std::sin(theta) * std::sin(phi)};
            b.vertex(n * radius, n, {u, v});
        }
    }
    const int stride = segments + 1;
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const auto i0 = static_cast<std::uint32_t>(r * stride + s);
            const auto i1 = static_cast<std::uint32_t>((r + 1) * stride + s);
            b.quad(i0, i1, i1 + 1, i0 + 1);
        }
    }
    return b.finish(name, color, roughness, metallic);
}

struct NoiseStats {
    double mean = 0.0;     // diferencia media por pixel (0..255)
    double p99 = 0.0;
    double changed = 0.0;  // % de pixeles con diferencia > 2
};

NoiseStats noiseBetween(const std::vector<asset::ImageRgba8>& frames, asset::ImageRgba8* heatmap) {
    NoiseStats stats;
    if (frames.size() < 2) return stats;
    const std::size_t pixels = static_cast<std::size_t>(frames[0].width) * frames[0].height;
    std::vector<float> worst(pixels, 0.0f);
    std::vector<float> all;
    all.reserve(pixels);
    double sum = 0.0;
    std::size_t count = 0;
    std::size_t changed = 0;
    for (std::size_t f = 1; f < frames.size(); ++f) {
        const auto& a = frames[f - 1].pixels;
        const auto& b = frames[f].pixels;
        if (a.size() != b.size() || a.size() < pixels * 4) continue;
        for (std::size_t i = 0; i < pixels; ++i) {
            const float d = (std::abs(int(a[i * 4]) - int(b[i * 4])) + std::abs(int(a[i * 4 + 1]) - int(b[i * 4 + 1])) +
                             std::abs(int(a[i * 4 + 2]) - int(b[i * 4 + 2]))) /
                            3.0f;
            sum += d;
            ++count;
            if (d > 2.0f) ++changed;
            worst[i] = std::max(worst[i], d);
            if (f == frames.size() - 1) all.push_back(d);
        }
    }
    if (count == 0) return stats;
    stats.mean = sum / static_cast<double>(count);
    stats.changed = 100.0 * static_cast<double>(changed) / static_cast<double>(count);
    std::sort(all.begin(), all.end());
    stats.p99 = all.empty() ? 0.0 : all[static_cast<std::size_t>(0.99 * static_cast<double>(all.size() - 1))];
    if (heatmap != nullptr) {
        heatmap->width = frames[0].width;
        heatmap->height = frames[0].height;
        heatmap->pixels.assign(pixels * 4, 255);
        for (std::size_t i = 0; i < pixels; ++i) {
            const auto v = static_cast<std::uint8_t>(std::clamp(worst[i] * 12.0f, 0.0f, 255.0f));
            heatmap->pixels[i * 4] = v;
            heatmap->pixels[i * 4 + 1] = static_cast<std::uint8_t>(v / 3);
            heatmap->pixels[i * 4 + 2] = static_cast<std::uint8_t>(v / 6);
        }
    }
    return stats;
}

// --- Descompresion BC: CPU contra GPU ---
// Bloques al azar (en BC7, los 8 modos por igual) subidos tal cual, copiados
// por la GPU a RGBA8 con un blit y comparados texel a texel con
// asset::decodeBlockCompressed. Devuelve el codigo de salida (0 = coinciden).
int runBcTest(const gfx::VulkanDevice& device) {
    struct Case {
        const char* name;
        asset::TextureFormat format;
        vk::Format vk_format;
        // BC7 tiene la interpolacion exacta en la especificacion: debe
        // coincidir. En BC1-BC5 cada GPU aproxima la suya (NVIDIA: 80/256 en
        // vez de 1/3, medido); el decodificador sigue la especificacion.
        int tolerance;
    };
    const Case cases[] = {
        {"BC1", asset::TextureFormat::Bc1, vk::Format::eBc1RgbaUnormBlock, 8},
        {"BC2", asset::TextureFormat::Bc2, vk::Format::eBc2UnormBlock, 8},
        {"BC3", asset::TextureFormat::Bc3, vk::Format::eBc3UnormBlock, 8},
        {"BC4", asset::TextureFormat::Bc4, vk::Format::eBc4UnormBlock, 8},
        {"BC5", asset::TextureFormat::Bc5, vk::Format::eBc5UnormBlock, 8},
        {"BC7", asset::TextureFormat::Bc7, vk::Format::eBc7UnormBlock, 0},
    };
    constexpr std::uint32_t kSize = 256;  // 64 x 64 bloques
    constexpr std::uint32_t kBlocksPerRow = kSize / 4;
    std::uint32_t seed = 12345u;
    const auto random_byte = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<std::uint8_t>(seed >> 24);
    };
    const vk::raii::Device& dev = device.handle();
    int failed = 0;
    for (const Case& c : cases) {
        const vk::FormatProperties properties = device.physicalDevice().getFormatProperties(c.vk_format);
        if (!(properties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eBlitSrc)) {
            std::cout << c.name << ": la GPU no copia desde este formato (sin BC o sin blit); se salta\n";
            continue;
        }
        asset::TextureData texture;
        texture.width = texture.height = kSize;
        texture.format = c.format;
        const std::uint32_t block_bytes = asset::blockBytes(c.format);
        const std::uint32_t blocks = kBlocksPerRow * kBlocksPerRow;
        texture.pixels.resize(static_cast<std::size_t>(blocks) * block_bytes);
        for (std::uint8_t& b : texture.pixels) b = random_byte();
        if (c.format == asset::TextureFormat::Bc7) {
            for (std::uint32_t k = 0; k < blocks; ++k) {
                const unsigned mode = k % 8;  // el bit mas bajo a 1 dice el modo
                std::uint8_t& first = texture.pixels[static_cast<std::size_t>(k) * 16];
                first = static_cast<std::uint8_t>((first & ~((2u << mode) - 1u)) | (1u << mode));
            }
        }

        struct Image {
            vk::raii::DeviceMemory memory{nullptr};
            vk::raii::Image image{nullptr};
        };
        const auto make_image = [&](vk::Format format, vk::ImageUsageFlags usage) {
            Image out;
            vk::ImageCreateInfo info{};
            info.imageType = vk::ImageType::e2D;
            info.format = format;
            info.extent = vk::Extent3D{kSize, kSize, 1};
            info.mipLevels = 1;
            info.arrayLayers = 1;
            info.samples = vk::SampleCountFlagBits::e1;
            info.tiling = vk::ImageTiling::eOptimal;
            info.usage = usage;
            info.initialLayout = vk::ImageLayout::eUndefined;
            out.image = vk::raii::Image(dev, info);
            const vk::MemoryRequirements requirements = out.image.getMemoryRequirements();
            vk::MemoryAllocateInfo allocate{};
            allocate.allocationSize = requirements.size;
            allocate.memoryTypeIndex =
                device.findMemoryType(requirements.memoryTypeBits, vk::MemoryPropertyFlagBits::eDeviceLocal);
            out.memory = vk::raii::DeviceMemory(dev, allocate);
            out.image.bindMemory(*out.memory, 0);
            return out;
        };
        const Image compressed =
            make_image(c.vk_format, vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc);
        const Image rgba = make_image(vk::Format::eR8G8B8A8Unorm,
                                      vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc);

        gfx::VulkanBuffer staging;
        staging.create(device, texture.pixels.size(), vk::BufferUsageFlagBits::eTransferSrc,
                       vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
        staging.write(texture.pixels.data(), texture.pixels.size());
        gfx::VulkanBuffer readback;
        readback.create(device, static_cast<vk::DeviceSize>(kSize) * kSize * 4, vk::BufferUsageFlagBits::eTransferDst,
                        vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);

        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        const vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        const auto transition = [&](const vk::raii::CommandBuffer& cmd, vk::Image image, vk::ImageLayout from,
                                    vk::ImageLayout to, vk::AccessFlags src, vk::AccessFlags dst) {
            vk::ImageMemoryBarrier barrier{};
            barrier.srcAccessMask = src;
            barrier.dstAccessMask = dst;
            barrier.oldLayout = from;
            barrier.newLayout = to;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = image;
            barrier.subresourceRange = range;
            cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer, {},
                                nullptr, nullptr, barrier);
        };
        device.submitOneTime([&](const vk::raii::CommandBuffer& cmd) {
            transition(cmd, *compressed.image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, {},
                       vk::AccessFlagBits::eTransferWrite);
            transition(cmd, *rgba.image, vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal, {},
                       vk::AccessFlagBits::eTransferWrite);
            vk::BufferImageCopy upload{};
            upload.imageSubresource = layers;
            upload.imageExtent = vk::Extent3D{kSize, kSize, 1};
            cmd.copyBufferToImage(*staging.handle(), *compressed.image, vk::ImageLayout::eTransferDstOptimal, upload);
            transition(cmd, *compressed.image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal,
                       vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eTransferRead);
            vk::ImageBlit blit{};
            blit.srcSubresource = layers;
            blit.dstSubresource = layers;
            blit.srcOffsets[1] = vk::Offset3D{static_cast<std::int32_t>(kSize), static_cast<std::int32_t>(kSize), 1};
            blit.dstOffsets[1] = blit.srcOffsets[1];
            cmd.blitImage(*compressed.image, vk::ImageLayout::eTransferSrcOptimal, *rgba.image,
                          vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eNearest);
            transition(cmd, *rgba.image, vk::ImageLayout::eTransferDstOptimal, vk::ImageLayout::eTransferSrcOptimal,
                       vk::AccessFlagBits::eTransferWrite, vk::AccessFlagBits::eTransferRead);
            vk::BufferImageCopy download{};
            download.imageSubresource = layers;
            download.imageExtent = vk::Extent3D{kSize, kSize, 1};
            cmd.copyImageToBuffer(*rgba.image, vk::ImageLayout::eTransferSrcOptimal, *readback.handle(), download);
        });

        const std::vector<std::uint8_t> cpu = asset::decodeBlockCompressed(texture);
        const auto* gpu = static_cast<const std::uint8_t*>(readback.mapped());
        if (cpu.size() != static_cast<std::size_t>(kSize) * kSize * 4 || gpu == nullptr) {
            std::cout << c.name << ": FALLO (la CPU no devolvio la imagen)\n";
            ++failed;
            continue;
        }
        int max_diff = 0;
        std::size_t bad_texels = 0;
        std::array<std::size_t, 8> bad_by_mode{};
        std::size_t first_bad = cpu.size();
        for (std::size_t texel = 0; texel < cpu.size() / 4; ++texel) {
            int texel_diff = 0;
            for (int ch = 0; ch < 4; ++ch) {
                texel_diff = std::max(texel_diff, std::abs(static_cast<int>(cpu[texel * 4 + ch]) -
                                                           static_cast<int>(gpu[texel * 4 + ch])));
            }
            max_diff = std::max(max_diff, texel_diff);
            if (texel_diff > c.tolerance) {
                ++bad_texels;
                if (first_bad == cpu.size()) first_bad = texel;
                const std::size_t x = texel % kSize;
                const std::size_t y = texel / kSize;
                bad_by_mode[((y / 4) * kBlocksPerRow + x / 4) % 8]++;
            }
        }
        const bool ok = bad_texels == 0;
        std::cout << c.name << ": " << (ok ? "OK" : "FALLO") << " (diferencia maxima " << max_diff << ", texeles fuera de "
                  << c.tolerance << ": " << bad_texels << " de " << kSize * kSize << ")\n";
        if (!ok) {
            ++failed;
            const std::size_t i = first_bad * 4;
            std::cout << "    primero: texel " << first_bad % kSize << "," << first_bad / kSize << " CPU ("
                      << int(cpu[i]) << "," << int(cpu[i + 1]) << "," << int(cpu[i + 2]) << "," << int(cpu[i + 3])
                      << ") GPU (" << int(gpu[i]) << "," << int(gpu[i + 1]) << "," << int(gpu[i + 2]) << ","
                      << int(gpu[i + 3]) << ")\n";
            if (c.format == asset::TextureFormat::Bc7) {
                std::cout << "    por modo:";
                for (int m = 0; m < 8; ++m) std::cout << " " << m << "=" << bad_by_mode[static_cast<std::size_t>(m)];
                std::cout << "\n";
            }
        }
    }
    return failed == 0 ? 0 : 1;
}

// --- --lod-zoom: los cambios de LOD no dejan huecos ---

// Esfera densa con relieve suave (192 x 96: ~36 000 triangulos, con LODs
// automaticos). Mismos vertices y orden que sphere(): soldada por posicion es
// cerrada, asi que va por mesh shaders si la GPU los tiene (como un modelo
// importado cerrado).
asset::ModelData bumpySphere(float radius, int segments, int rings, const core::Vec4& color) {
    MeshBuilder b;
    const auto surface = [&](float theta, float phi) {
        const core::Vec3 dir{std::sin(theta) * std::cos(phi), std::cos(theta), -std::sin(theta) * std::sin(phi)};
        return dir * (radius * (1.0f + 0.035f * std::sin(7.0f * phi) * std::sin(6.0f * theta)));
    };
    for (int r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float theta = v * kPi;
        for (int s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float phi = u * 2.0f * kPi;
            const core::Vec3 p = surface(theta, phi);
            // Normal: producto de las tangentes (diferencias centrales); en los
            // polos, la radial. Hacia fuera.
            constexpr float e = 1e-3f;
            const core::Vec3 n = core::cross(surface(theta, phi + e) - surface(theta, phi - e),
                                             surface(theta + e, phi) - surface(theta - e, phi));
            const float length = core::length(n);
            core::Vec3 normal = length > 1e-9f ? n * (1.0f / length) : core::normalize(p);
            if (core::dot(normal, p) < 0.0f) normal = normal * -1.0f;
            b.vertex(p, normal, {u, v});
        }
    }
    const int stride = segments + 1;
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const auto i0 = static_cast<std::uint32_t>(r * stride + s);
            const auto i1 = static_cast<std::uint32_t>((r + 1) * stride + s);
            b.quad(i0, i1, i1 + 1, i0 + 1);
        }
    }
    return b.finish("Esfera LOD", color, 0.5f, 0.0f);
}

// La camara se aleja de la esfera (de 2,5 a 30 m, exponencial, como el zoom
// del editor) y vuelve, 4 s cada tramo a 60 FPS (el fundido de LOD va por
// tiempo de reloj), dos veces: sin LODs (referencia) y con ellos. En cada
// frame, los pixeles del interior de la silueta de la referencia (erosionada
// 2 px) que con LODs no son de la esfera son huecos: un cambio de LOD no
// debe dejarlos. Antes, por mesh shaders, el nivel que entraba se recortaba
// con la trama del fundido y el que salia no se dibujaba: la esfera se
// vaciaba y se rellenaba en 0,35 s en cada cambio (parpadeo). Devuelve el
// codigo de salida (0 = sin huecos, 5 = algun frame con mas del 2 %).
int runLodZoom(dm::Window& window, gfx::VulkanRenderer& renderer, const Options& options) {
    scene::Scene scene;
    scene.initialize();
    scene.setDayCycleEnabled(false);
    scene.setTimeOfDayHours(options.hour);
    scene.spawnStatic(scene.addModel(box({150.0f, 0.05f, 150.0f}, {0.45f, 0.45f, 0.45f, 1.0f}, 0.7f, 0.0f, "Suelo")),
                      core::translate(core::Vec3{0.0f, -0.05f, 0.0f}));
    // Verde y con algo de emision: se distingue del cielo y del suelo tambien
    // en la cara a la sombra.
    asset::ModelData ball = bumpySphere(1.0f, 192, 96, {0.05f, 0.85f, 0.08f, 1.0f});
    ball.materials[0].emissive = core::Vec3{0.0f, 0.35f, 0.0f};
    if (options.skinned) {
        // Personaje: un segundo hueso (los vertices siguen en el primero). Sin
        // clusteres, como los animados importados.
        ball.nodes.push_back(asset::Node{"Hueso", 0, core::Mat4::identity()});
        ball.bones.push_back(asset::Bone{"Hueso", 1, core::Mat4::identity()});
    } else {
        // Como al importarlo: en clusteres de ~1024 triangulos (con pocos
        // meshlets cada uno, asi que sus lotes van por mesh shaders si la GPU
        // los tiene).
        asset::clusterSubmeshes(ball);
    }
    const std::size_t lod_count = asset::generateLods(ball);
    std::cout << "Esfera: " << ball.indices.size() / 3 << " triangulos en " << ball.submeshes.size() << " clusteres, "
              << lod_count << " LODs (error:";
    for (const asset::MeshLod& lod : ball.lods) std::cout << " " << lod.error;
    std::cout << ")\n";
    if (lod_count == 0) {
        std::cerr << "La esfera no tiene LODs\n";
        return 1;
    }
    const std::uint32_t ball_index = scene.addModel(std::move(ball));
    core::Vec3 center{0.0f, 1.2f, 0.0f};
    if (options.skinned) {
        // De pie en el origen, 2 m de alto: el centro de su esfera, a 1 m.
        scene.spawnActor(ball_index, 0.0f, 0.0f, 2.0f, 0.0f);
        center = scene.actors().back().bounds_center;
    } else {
        scene.spawnStatic(ball_index, core::translate(center));
    }
    scene.camera().setAspectRatio(static_cast<float>(options.width) / static_cast<float>(options.height));
    renderer.uploadModels(scene);

    const core::Vec3 direction = core::normalize(core::Vec3{0.3f, 0.25f, 1.0f});
    constexpr int kSteps = 240;  // por tramo: 4 s a 60 FPS
    constexpr int kFrames = kSteps * 2;
    constexpr float kNear = 2.5f;
    // Los personajes cambian de nivel mas lejos (menos error: kAnimatedLodPixels).
    const float kFar = options.skinned ? 45.0f : 30.0f;
    // Despues, la camara va y viene deprisa alrededor de la distancia del
    // primer cambio de nivel (el zoom con la rueda): +-25 % cada 6 frames.
    // El cambio contrario llega 2 o 3 frames despues del anterior, antes de
    // que acabe el fundido (0,35 s de tiempo real) entre 9 y 60 FPS: los
    // fundidos vuelven atras a medias.
    constexpr int kOscillation = 150;
    constexpr int kOscillationPeriod = 6;
    float switch_distance = 0.0f;  // la de la pasada de prueba (0: sin cambios)
    const auto distance_at = [&](int i) {
        if (i >= kFrames) {
            const float phase = 6.2831853f * static_cast<float>(i - kFrames) / static_cast<float>(kOscillationPeriod);
            return switch_distance * std::exp(0.25f * std::sin(phase));
        }
        const float t = i < kSteps ? static_cast<float>(i) / static_cast<float>(kSteps - 1)
                                   : 1.0f - static_cast<float>(i - kSteps) / static_cast<float>(kSteps - 1);
        return kNear * std::pow(kFar / kNear, t);
    };
    const dm::Input input;
    auto next_frame = std::chrono::steady_clock::now();
    const auto frame = [&](float distance) {
        window.pumpEvents();
        renderer.applyPendingResize();
        scene.placeCamera(center + direction * distance, center);
        scene.update(input, 1.0f / 60.0f);
        renderer.drawFrame(scene);
        // A 60 FPS (si el frame tarda mas, sin esperar).
        next_frame += std::chrono::microseconds(16667);
        const auto now = std::chrono::steady_clock::now();
        if (next_frame > now) {
            std::this_thread::sleep_until(next_frame);
        } else {
            next_frame = now;
        }
    };
    // Pixeles de la esfera (verde dominante) y su interior (toda la vecindad
    // de 5x5 dentro: erosion separable). La referencia, solo verde fuerte (la
    // esfera es verde puro): el suelo que su emision tine de verde cerca de
    // la camara roza el umbral normal, y la exposicion automatica (por tiempo
    // real) no queda igual entre pasadas cuando la camara va y viene deprisa.
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    const auto model_mask = [&](const asset::ImageRgba8& image, bool strict) {
        width = image.width;
        height = image.height;
        std::vector<std::uint8_t> mask(static_cast<std::size_t>(width) * height);
        for (std::size_t i = 0; i < mask.size(); ++i) {
            const int r = image.pixels[i * 4];
            const int g = image.pixels[i * 4 + 1];
            const int b = image.pixels[i * 4 + 2];
            mask[i] = g > 30 && g * 100 > std::max(r, b) * (strict ? 400 : 135) ? 1 : 0;
        }
        return mask;
    };
    const auto erode = [&](const std::vector<std::uint8_t>& mask) {
        constexpr int kRadius = 2;
        const int w = static_cast<int>(width);
        const int h = static_cast<int>(height);
        std::vector<std::uint8_t> rows(mask.size(), 0);
        std::vector<std::uint8_t> out(mask.size(), 0);
        for (int y = 0; y < h; ++y) {
            for (int x = kRadius; x < w - kRadius; ++x) {
                bool all = true;
                for (int d = -kRadius; d <= kRadius && all; ++d) all = mask[static_cast<std::size_t>(y * w + x + d)] != 0;
                rows[static_cast<std::size_t>(y * w + x)] = all ? 1 : 0;
            }
        }
        for (int y = kRadius; y < h - kRadius; ++y) {
            for (int x = 0; x < w; ++x) {
                bool all = true;
                for (int d = -kRadius; d <= kRadius && all; ++d) all = rows[static_cast<std::size_t>((y + d) * w + x)] != 0;
                out[static_cast<std::size_t>(y * w + x)] = all ? 1 : 0;
            }
        }
        return out;
    };

    const gfx::PostProcessSettings base = renderer.postProcess();
    const auto set_lods = [&](bool on) {
        gfx::PostProcessSettings post = base;
        post.lods = on;
        renderer.setPostProcess(post);
    };

    // --- Prueba: la distancia del primer cambio de nivel, alejandose ---
    set_lods(true);
    for (int i = 0; i < 60; ++i) frame(distance_at(0));
    for (int i = 0; i < kSteps && switch_distance == 0.0f; ++i) {
        frame(distance_at(i));
        if (renderer.lodFadeCount() > 0) switch_distance = distance_at(i);
    }
    const int total_frames = switch_distance > 0.0f ? kFrames + kOscillation : kFrames;
    if (switch_distance > 0.0f) {
        std::cout << "Primer cambio de nivel a " << std::setprecision(3) << switch_distance
                  << " m: despues del recorrido, " << kOscillation << " frames entre "
                  << switch_distance * std::exp(-0.25f) << " y " << switch_distance * std::exp(0.25f) << " m\n";
    }

    // --- Referencia: sin LODs ---
    set_lods(false);
    for (int i = 0; i < 60; ++i) frame(distance_at(0));
    std::vector<std::vector<bool>> interior(static_cast<std::size_t>(total_frames));
    std::vector<std::size_t> interior_count(static_cast<std::size_t>(total_frames), 0);
    for (int i = 0; i < total_frames; ++i) {
        frame(distance_at(i));
        asset::ImageRgba8 image;
        if (!renderer.readSceneImage(image)) {
            std::cerr << "No se pudo leer la imagen\n";
            return 1;
        }
        const std::vector<std::uint8_t> inside = erode(model_mask(image, true));
        interior[static_cast<std::size_t>(i)].assign(inside.size(), false);
        for (std::size_t p = 0; p < inside.size(); ++p) {
            if (inside[p] == 0) continue;
            interior[static_cast<std::size_t>(i)][p] = true;
            ++interior_count[static_cast<std::size_t>(i)];
        }
    }

    // --- Con LODs (los fundidos de la entrada terminan antes de medir) ---
    set_lods(true);
    for (int i = 0; i < 60; ++i) frame(distance_at(0));
    double worst = 0.0;
    int worst_frame = -1;
    int bad_frames = 0;
    int changes = 0;
    int fades = 0;
    // El tramo que oscila, aparte (sus cambios no se escriben uno a uno).
    double oscillation_worst = 0.0;
    int oscillation_bad = 0;
    int oscillation_fades = 0;
    std::uint64_t last_triangles = renderer.lodTriangles();
    std::size_t last_fading = renderer.lodFadeCount();
    asset::ImageRgba8 worst_image;
    std::vector<std::uint8_t> worst_holes;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < total_frames; ++i) {
        frame(distance_at(i));
        asset::ImageRgba8 image;
        if (!renderer.readSceneImage(image)) {
            std::cerr << "No se pudo leer la imagen\n";
            return 1;
        }
        const std::vector<std::uint8_t> mask = model_mask(image, false);
        const std::vector<bool>& inside = interior[static_cast<std::size_t>(i)];
        std::size_t holes = 0;
        for (std::size_t p = 0; p < mask.size() && p < inside.size(); ++p) {
            if (inside[p] && mask[p] == 0) ++holes;
        }
        const std::size_t count = interior_count[static_cast<std::size_t>(i)];
        const double ratio = count > 0 ? static_cast<double>(holes) / static_cast<double>(count) : 0.0;
        // Un cambio de los triangulos dibujados (escenario): empieza o termina
        // un fundido. Los personajes no cuentan ahi: para ellos, los fundidos.
        const bool oscillating = i >= kFrames;
        const std::uint64_t triangles = renderer.lodTriangles();
        if (triangles != last_triangles) {
            ++changes;
            if (changes <= 24 && !oscillating) {
                std::cout << "  frame " << std::setw(3) << i << "  " << std::setw(6) << std::setprecision(2)
                          << distance_at(i) << " m  triangulos " << std::setw(6) << last_triangles << " -> "
                          << std::setw(6) << triangles << "  huecos " << std::setprecision(2) << ratio * 100.0
                          << " %\n";
            }
            last_triangles = triangles;
        }
        const std::size_t fading = renderer.lodFadeCount();
        if (fading > 0 && last_fading == 0) {
            ++fades;
            if (oscillating) ++oscillation_fades;
            if (options.skinned && fades <= 24 && !oscillating) {
                std::cout << "  frame " << std::setw(3) << i << "  " << std::setw(6) << std::setprecision(2)
                          << distance_at(i) << " m  empieza un fundido de LOD  huecos " << std::setprecision(2)
                          << ratio * 100.0 << " %\n";
            }
        }
        last_fading = fading;
        if (ratio > 0.02) ++bad_frames;
        if (oscillating) {
            oscillation_worst = std::max(oscillation_worst, ratio);
            if (ratio > 0.02) ++oscillation_bad;
        }
        if (ratio > worst) {
            worst = ratio;
            worst_frame = i;
            if (!options.out.empty()) {
                worst_image = image;
                worst_holes.assign(mask.size(), 0);
                for (std::size_t p = 0; p < mask.size() && p < inside.size(); ++p) {
                    worst_holes[p] = inside[p] && mask[p] == 0 ? 1 : 0;
                }
            }
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (total_frames > kFrames) {
        std::cout << std::setprecision(2) << "  oscilando: " << kOscillation << " frames, " << oscillation_fades
                  << " fundidos empezados (y los que vuelven atras); huecos: peor " << oscillation_worst * 100.0
                  << " %, frames con mas del 2 %: " << oscillation_bad << "\n";
    }
    std::cout << std::setprecision(2) << "LOD zoom: " << total_frames << " frames (" << total_frames / seconds
              << " FPS), " << changes << " cambios de triangulos, " << fades << " fundidos; huecos: peor "
              << worst * 100.0 << " %";
    if (worst_frame >= 0) std::cout << " (frame " << worst_frame << ", " << distance_at(worst_frame) << " m)";
    std::cout << ", frames con mas del 2 %: " << bad_frames << " -> " << (bad_frames == 0 ? "OK" : "FALLA") << "\n";
    if (!options.out.empty() && !worst_image.pixels.empty()) {
        std::filesystem::create_directories(options.out);
        asset::saveImagePng(options.out / "lod_peor.png", worst_image);
        // Los huecos en rojo encima.
        asset::ImageRgba8 marked = worst_image;
        for (std::size_t p = 0; p < worst_holes.size(); ++p) {
            if (worst_holes[p] == 0) continue;
            marked.pixels[p * 4] = 255;
            marked.pixels[p * 4 + 1] = 0;
            marked.pixels[p * 4 + 2] = 0;
        }
        asset::saveImagePng(options.out / "lod_huecos.png", marked);
        std::cout << "Capturas en " << options.out.string() << "\n";
    }
    return bad_frames == 0 ? 0 : 5;
}

}  // namespace

int main(int argc, char** argv) {
    const Options options = parse(argc, argv);
    if (!options.tier.empty()) {
#if defined(_WIN32)
        _putenv_s("CRAMION_HARDWARE_TIER", options.tier.c_str());
#else
        setenv("CRAMION_HARDWARE_TIER", options.tier.c_str(), 1);
#endif
    }
    if (options.compat) {
#if defined(_WIN32)
        _putenv_s("CRAMION_VK_COMPAT", "1");
#else
        setenv("CRAMION_VK_COMPAT", "1", 1);
#endif
    }
    try {
        dm::Window window;
        if (!window.create({.title = L"Cramion render bench", .width = options.width, .height = options.height,
                            .resizable = false, .visible = false})) {
            std::cerr << "No se pudo crear la ventana\n";
            return 1;
        }
        gfx::EngineInfo info;
        info.app_name = "cramion_render_bench";
        info.enable_validation = options.validation;
#if defined(__linux__) && !defined(__ANDROID__)
        // Linux: la conexion y la ventana de Xlib (vive mas que el renderizador).
        const gfx::XlibWindow xlib{window.handle()->display, window.handle()->window};
        const gfx::NativeWindow native = &xlib;
#else
        const gfx::NativeWindow native = window.handle();
#endif
        gfx::VulkanRenderer renderer;
        renderer.initialize(info, native, window.width(), window.height());
        renderer.setEditorHelpersEnabled(false);
        if (options.bc_test) return runBcTest(renderer.device());

        gfx::GraphicsSettings graphics = renderer.graphicsSettings();
        graphics.vsync = false;
        graphics.adaptive = options.adaptive || options.budget_level >= 0;
        if (options.shadow_res > 0) graphics.shadow_resolution = options.shadow_res;
        if (options.upscaler == "taa") graphics.upscaler = gfx::Upscaler::Taa;
        else if (options.upscaler == "fsr1") graphics.upscaler = gfx::Upscaler::Fsr1;
        else if (options.upscaler == "fsr3") graphics.upscaler = gfx::Upscaler::Fsr3;
        else if (options.upscaler == "dlss") graphics.upscaler = gfx::Upscaler::Dlss;
        else graphics.upscaler = gfx::Upscaler::Off;
        graphics.quality = gfx::UpscaleQuality::Native;
        if (options.quality == "quality") graphics.quality = gfx::UpscaleQuality::Quality;
        else if (options.quality == "balanced") graphics.quality = gfx::UpscaleQuality::Balanced;
        else if (options.quality == "performance") graphics.quality = gfx::UpscaleQuality::Performance;
        else if (options.quality == "ultra") graphics.quality = gfx::UpscaleQuality::UltraPerformance;
        else if (options.quality.empty() && options.scale < 0.999f && graphics.upscaler != gfx::Upscaler::Off) {
            graphics.quality = gfx::UpscaleQuality::Custom;
            graphics.custom_scale = options.scale;
        }
        renderer.setGraphicsSettings(graphics);
        if (options.freeze_budget || options.budget_level >= 0) renderer.setBudgetSuspended(true);
        if (options.budget_level >= 0) {
            renderer.setBudgetStartLevel(gfx::Lever::RenderScale, static_cast<std::uint8_t>(options.budget_level));
        }
        if (options.rt >= 0) renderer.setRayTracingEnabled(options.rt != 0 && renderer.rayTracingSupported());
        // Nada que se mueva solo: sin nubes (el viento las mueve), salvo que
        // se pidan para medir su coste.
        renderer.setCloudsEnabled(options.clouds);
        if (options.bounces > 0) {
            renderer.setPathTracingBounces(static_cast<std::uint32_t>(options.bounces));
            renderer.setPathTracingRealtimeBounces(static_cast<std::uint32_t>(options.bounces));
        }
        if (options.sun_angle > 0.0f) renderer.setPathTracingSunAngle(options.sun_angle);
        if (options.ptrt) renderer.setPathTracingRealtimeEnabled(true);
        if (options.pt) {
            renderer.setPathTracingMaxSamples(100000);
            renderer.setPathTracingEnabled(true);
        }
        if (options.lite >= 0) renderer.setLiteLightingForced(options.lite != 0);
        if (options.lod_zoom) {
            const int code = runLodZoom(window, renderer, options);
            renderer.waitIdle();
            renderer.shutdown();
            window.destroy();
            if (code == 0) std::cout << "OK\n";
            return code;
        }

        scene::Scene scene;
        scene.initialize();
        scene.setDayCycleEnabled(false);
        scene.setTimeOfDayHours(options.hour);

        const demo::SceneEntry* demo_entry = nullptr;
        for (const demo::SceneEntry& entry : demo::kScenes) {
            if (options.demo == entry.name) demo_entry = &entry;
        }
        const std::filesystem::path assets_root =
            !options.assets.empty() ? options.assets : gfx::shaders::directory().parent_path().parent_path().parent_path() / "build" / "assets";
        const auto add = [&](asset::ModelData model, const core::Mat4& transform) {
            const std::uint32_t index = scene.addModel(std::move(model));
            scene.spawnStatic(index, transform);
        };
        if (demo_entry != nullptr) {
            const std::uint32_t model = scene.loadModel(assets_root / demo_entry->file, /*force_static=*/true);
            for (const demo::MaterialTweak& tweak : demo_entry->tweaks) {
                scene.overrideMaterial(model, tweak.material, tweak.roughness, tweak.metallic, tweak.reflectance,
                                       tweak.albedo_scale, tweak.base_color);
            }
            scene.setDirectXNormalMaps(model, demo_entry->directx_normals);
            scene.spawnStatic(model);
            if (demo_entry->ground != nullptr) {
                scene.spawnStatic(scene.loadModel(assets_root / demo_entry->ground, /*force_static=*/true));
            }
            renderer.setWeather(demo_entry->wetness, demo_entry->puddles);
            renderer.setWater(demo_entry->water_center, demo_entry->water_radii);
            if (demo_entry->environment != nullptr && renderer.loadEnvironment(assets_root / demo_entry->environment)) {
                scene.setFixedSun(renderer.environmentSunDirection());
            }
        } else if (options.far_scene) {
        add(box({150.0f, 0.05f, 150.0f}, {0.55f, 0.55f, 0.52f, 1.0f}, 0.6f, 0.0f, "Suelo"),
            core::translate(core::Vec3{0.0f, -0.05f, -100.0f}));
        for (int i = 0; i < 24; ++i) {
            const float z = 2.0f - 6.0f * static_cast<float>(i);
            const float x = (i % 2 == 0 ? -1.0f : 1.0f) * (2.0f + 0.15f * static_cast<float>(i));
            add(box({0.25f, 1.5f, 0.25f}, {0.6f, 0.58f, 0.55f, 1.0f}, 0.5f, 0.0f, "Columna"),
                core::translate(core::Vec3{x, 1.5f, z}));
            add(box({0.3f, 0.15f, 0.3f}, {0.7f, 0.4f, 0.3f, 1.0f}, 0.5f, 0.0f, "Caja"),
                core::translate(core::Vec3{-x * 0.4f, 0.15f, z - 2.0f}));
        }
        scene.placeCamera(core::Vec3{0.0f, 1.8f, 8.0f}, core::Vec3{0.0f, 0.6f, -40.0f});
        gfx::PostProcessSettings post = renderer.postProcess();
        post.volumetric_light = true;
        post.volumetric_density = 0.0015f;
        post.fog_density = 0.0006f;
        post.contact_shadow_length = 1.0f;  // el del Overthrow Arena
        renderer.setPostProcess(post);
        } else {
        add(box({12.0f, 0.05f, 12.0f}, {0.55f, 0.55f, 0.52f, 1.0f}, 0.32f, 0.0f, "Suelo"),
            core::translate(core::Vec3{0.0f, -0.05f, 0.0f}));
        // Pocos poligonos: el borde de la sombra facetado (el caso del terminador).
        add(sphere(0.8f, 12, 8, {0.8f, 0.3f, 0.25f, 1.0f}, 0.28f, 0.0f, "Esfera facetada"),
            core::translate(core::Vec3{-1.6f, 0.8f, 0.0f}));
        add(sphere(0.7f, 48, 24, {0.95f, 0.8f, 0.55f, 1.0f}, 0.18f, 1.0f, "Esfera metal"),
            core::translate(core::Vec3{1.5f, 0.7f, 0.6f}));
        add(sphere(0.5f, 48, 24, {0.3f, 0.5f, 0.9f, 1.0f}, 0.45f, 0.0f, "Esfera satinada"),
            core::translate(core::Vec3{0.2f, 0.5f, 2.0f}));
        add(box({4.0f, 1.6f, 0.2f}, {0.75f, 0.72f, 0.68f, 1.0f}, 0.55f, 0.0f, "Pared"),
            core::translate(core::Vec3{0.0f, 1.6f, -2.8f}));
        for (int i = 0; i < 3; ++i) {
            add(box({0.18f, 1.2f, 0.18f}, {0.5f, 0.48f, 0.45f, 1.0f}, 0.4f, 0.0f, "Columna"),
                core::translate(core::Vec3{-2.5f + 2.5f * static_cast<float>(i), 1.2f, -1.4f}));
        }
        if (!options.model.empty() && std::filesystem::exists(options.model)) {
            const std::uint32_t index = scene.loadModel(options.model);
            scene.spawnStatic(index, core::translate(core::Vec3{-0.2f, 1.0f, 0.7f}));
        }
        // Luces locales con bombilla grande (penumbra de los rayos).
        scene::PointLight point;
        point.position = core::Vec3{-0.8f, 2.6f, 1.6f};
        point.color = core::Vec3{1.0f, 0.82f, 0.6f};
        point.intensity = 18.0f;
        point.range = 12.0f;
        point.source_radius = 0.25f;
        scene.lights().points.push_back(point);
        scene::SpotLight spot;
        spot.position = core::Vec3{2.8f, 3.4f, 2.2f};
        spot.direction = core::normalize(core::Vec3{-0.6f, -1.0f, -0.5f});
        spot.intensity = 40.0f;
        spot.source_radius = 0.15f;
        scene.lights().spots.push_back(spot);
        scene.placeCamera(core::Vec3{0.4f, 2.1f, 6.2f}, core::Vec3{0.0f, 0.8f, 0.0f});
        }
        if (demo_entry != nullptr) scene.placeCamera(demo_entry->camera, demo_entry->target);
        const core::Vec3 camera_home = options.has_camera
                                           ? core::Vec3{options.camera[0], options.camera[1], options.camera[2]}
                                       : demo_entry != nullptr ? demo_entry->camera
                                       : options.far_scene          ? core::Vec3{0.0f, 1.8f, 8.0f}
                                                              : core::Vec3{0.4f, 2.1f, 6.2f};
        const core::Vec3 camera_target = options.has_camera
                                             ? core::Vec3{options.camera[3], options.camera[4], options.camera[5]}
                                         : demo_entry != nullptr ? demo_entry->target
                                         : options.far_scene          ? core::Vec3{0.0f, 0.6f, -40.0f}
                                                                : core::Vec3{0.0f, 0.8f, 0.0f};
        if (options.has_camera) scene.placeCamera(camera_home, camera_target);
        if (options.flashlight) {
            scene::SpotLight flashlight;
            flashlight.position = camera_home + core::Vec3{0.3f, -0.3f, 0.0f};
            flashlight.direction = core::normalize(camera_target - flashlight.position);
            flashlight.intensity = 60.0f;
            flashlight.range = options.flashlight_range;
            scene.lights().spots.push_back(flashlight);
        }
        if (options.fog_density >= 0.0f || options.volumetric_steps > 0) {
            gfx::PostProcessSettings post = renderer.postProcess();
            post.volumetric_light = true;
            if (options.fog_density >= 0.0f) post.volumetric_density = options.fog_density;
            if (options.volumetric_steps > 0) post.volumetric_steps = options.volumetric_steps;
            renderer.setPostProcess(post);
        }
        if (!options.animated.empty()) {
            // Entre la camara y su objetivo, a un tercio, mirando a la camara.
            const core::Vec3 spot = camera_home + (camera_target - camera_home) * 0.33f;
            const core::Vec3 to_camera = camera_home - spot;
            scene.spawnActor(scene.loadModel(options.animated), spot.x, spot.z, 1.8f, std::atan2(to_camera.x, to_camera.z));
        }
        scene.camera().setAspectRatio(static_cast<float>(options.width) / static_cast<float>(options.height));
        renderer.uploadModels(scene);

        // Presets del editor (GraphicsConfig): la misma idea, sin depender de el.
        if (!options.preset.empty()) {
            gfx::PostProcessSettings post = renderer.postProcess();
            if (options.preset == "low") {
                post.global_illumination = post.reflections = post.volumetric_light = false;
                post.contact_shadows = post.light_shafts = false;
            } else if (options.preset == "medium") {
                post.volumetric_light = false;
            }
            renderer.setPostProcess(post);
        }

        if (options.volumetric >= 0) {
            gfx::PostProcessSettings post = renderer.postProcess();
            post.volumetric_light = options.volumetric != 0;
            renderer.setPostProcess(post);
        }
        if (options.cloud_steps > 0) {
            gfx::PostProcessSettings post = renderer.postProcess();
            post.cloud_steps = std::clamp(options.cloud_steps, 8, 128);
            renderer.setPostProcess(post);
        }
        if (options.sky && !options.orbit) {
            scene.placeCamera(camera_home, camera_home + core::Vec3{0.0f, 0.5f, -1.0f});
        }

        const dm::Input input;
        int orbit_frame = 0;
        const auto frame = [&]() {
            window.pumpEvents();
            renderer.applyPendingResize();
            if (options.orbit) {
                // 20 grados por segundo (a 60 FPS) alrededor del objetivo.
                const float angle = static_cast<float>(orbit_frame++) * (20.0f / 60.0f) * (kPi / 180.0f);
                const core::Vec3 offset = camera_home - camera_target;
                const float c = std::cos(angle);
                const float s = std::sin(angle);
                scene.placeCamera(camera_target + core::Vec3{offset.x * c - offset.z * s, offset.y, offset.x * s + offset.z * c},
                                  camera_target);
            }
            scene.update(input, 1.0f / 60.0f);
            renderer.drawFrame(scene);
        };
        for (int i = 0; i < options.warmup; ++i) frame();

        // --- Tiempos ---
        std::map<std::string, double> pass_ms;
        std::vector<std::string> order;
        double gpu_total = 0.0;
        int gpu_samples = 0;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < options.frames; ++i) {
            frame();
            // Sin la media del perfilador (olvida muy despacio lo caro de los
            // primeros frames): lo de cada frame medido, y una pasada que ese
            // frame no se grabo cuenta 0.
            const auto& timings = renderer.gpuProfiler().lastTimings();
            if (!timings.empty()) {
                for (const gfx::GpuTiming& t : timings) {
                    if (!pass_ms.count(t.name)) order.push_back(t.name);
                    pass_ms[t.name] += t.milliseconds;
                }
                gpu_total += renderer.gpuProfiler().lastTotalMilliseconds();
                ++gpu_samples;
            }
        }
        renderer.waitIdle();
        const double cpu_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / options.frames;

        std::cout << std::fixed << std::setprecision(3);
        std::cout << "GPU: " << renderer.device().name() << "\n";
        std::cout << "Resolucion interna: " << renderer.renderExtent().width << "x" << renderer.renderExtent().height
                  << ", RT " << (renderer.rayTracingActive() ? "si" : "no") << "\n";
        std::cout << "Frame (pared): " << cpu_ms << " ms, GPU media " << (gpu_samples ? gpu_total / gpu_samples : 0.0)
                  << " ms\n";
        {
            static constexpr const char* kUpscalerNames[] = {"ninguno", "TAA", "FSR 1", "FSR 3", "DLSS"};
            const auto active = static_cast<std::size_t>(renderer.activeUpscaler());
            std::cout << "Escalador: " << (active < 5 ? kUpscalerNames[active] : "?");
            if (!renderer.upscalerStatus().empty()) std::cout << " (" << renderer.upscalerStatus() << ")";
            std::cout << "\n";
        }
        if (options.ptrt) {
            std::cout << "Path tracing: tiempo real, " << renderer.pathTracingRealtimeStatus() << "\n";
        } else if (options.pt) {
            std::cout << "Path tracing: referencia, " << renderer.pathTracingSamples() << " muestras\n";
        }
        for (const std::string& name : order) {
            std::cout << "  " << std::setw(34) << std::left << name << std::right << std::setw(8)
                      << (gpu_samples ? pass_ms[name] / gpu_samples : 0.0) << " ms\n";
        }

        // --- En movimiento: la luz da vueltas y la camara se desplaza ---
        if (options.move) {
            // (Los escenarios de demostracion no tienen luces puntuales.)
            const bool has_point = !scene.lights().points.empty();
            const scene::PointLight base = has_point ? scene.lights().points.front() : scene::PointLight{};
            for (int i = 0; i < 90; ++i) {
                const float t = static_cast<float>(i) / 30.0f;
                if (has_point) {
                    scene.lights().points.front().position =
                        base.position + core::Vec3{1.6f * std::sin(t * 2.0f), 0.0f, 1.2f * std::cos(t * 2.0f)};
                }
                // Con --orbit la camara ya la mueve frame(); sin el, de lado a lado.
                if (!options.orbit) {
                    scene.placeCamera(camera_home + core::Vec3{1.5f * std::sin(t * 0.8f), 0.0f, 0.0f}, camera_target);
                }
                frame();
            }
            asset::ImageRgba8 image;
            if (!options.out.empty() && renderer.readSceneImage(image)) {
                std::filesystem::create_directories(options.out);
                asset::saveImagePng(options.out / "movimiento.png", image);
            }
        }

        // --- Render Texture leida a la CPU (la camara propia del MCP) ---
        if (options.rt_check) {
            const auto spread = [](const asset::ImageRgba8& image) {
                // Desviacion de la luminancia: 0 en una imagen de un solo color.
                double sum = 0.0, sum2 = 0.0;
                const std::size_t count = image.pixels.size() / 4;
                for (std::size_t i = 0; i < count; ++i) {
                    const double y = 0.2126 * image.pixels[i * 4] + 0.7152 * image.pixels[i * 4 + 1] +
                                     0.0722 * image.pixels[i * 4 + 2];
                    sum += y;
                    sum2 += y * y;
                }
                const double mean = count > 0 ? sum / static_cast<double>(count) : 0.0;
                return count > 0 ? std::sqrt(std::max(sum2 / static_cast<double>(count) - mean * mean, 0.0)) : 0.0;
            };
            asset::ImageRgba8 before;
            frame();
            renderer.readSceneImage(before);
            // Otra camara: de lado y mas alta, mirando al mismo punto.
            scene::Camera view = scene.camera();
            view.setPosition(camera_target + core::Vec3{7.0f, 4.0f, 3.0f});
            view.lookAt(camera_target);
            const std::int32_t id = renderer.createRenderTexture(640, 360);
            asset::ImageRgba8 shot;
            const bool drawn = id >= 0 && renderer.renderToTexture(scene, view, id);
            const bool read = drawn && renderer.readRenderTexture(id, shot);
            if (id >= 0) renderer.destroyRenderTexture(id);
            frame();
            asset::ImageRgba8 after;
            renderer.readSceneImage(after);
            // La pantalla no cambia por haber dibujado la otra camara.
            double screen_diff = 0.0;
            if (before.pixels.size() == after.pixels.size() && !before.pixels.empty()) {
                for (std::size_t i = 0; i < before.pixels.size(); ++i) {
                    screen_diff += std::abs(static_cast<int>(before.pixels[i]) - static_cast<int>(after.pixels[i]));
                }
                screen_diff /= static_cast<double>(before.pixels.size());
            }
            const double shot_spread = read ? spread(shot) : 0.0;
            const bool ok = read && shot.width == 640 && shot.height == 360 && shot_spread > 4.0 && screen_diff < 2.0;
            std::cout << "Render Texture: dibujada " << (drawn ? "si" : "no") << ", leida " << (read ? "si" : "no") << " ("
                      << shot.width << "x" << shot.height << "), desviacion " << shot_spread
                      << ", la pantalla cambia " << screen_diff << " /255 -> " << (ok ? "OK" : "FALLA") << "\n";
            if (!options.out.empty() && read) {
                std::filesystem::create_directories(options.out);
                asset::saveImagePng(options.out / "render_texture.png", shot);
            }
            if (!ok) {
                renderer.waitIdle();
                renderer.shutdown();
                window.destroy();
                return 3;
            }
        }

        // --- Ruido temporal (camara quieta) ---
        if (options.noise_frames > 1 && !options.move) {
            std::vector<asset::ImageRgba8> images;
            for (int i = 0; i < options.noise_frames; ++i) {
                frame();
                asset::ImageRgba8 image;
                if (renderer.readSceneImage(image)) images.push_back(std::move(image));
            }
            asset::ImageRgba8 heatmap;
            const NoiseStats stats = noiseBetween(images, options.out.empty() ? nullptr : &heatmap);
            std::cout << "Ruido temporal: media " << stats.mean << " /255, p99 " << stats.p99 << ", cambian "
                      << stats.changed << " % de los pixeles\n";
            if (!options.out.empty() && !images.empty()) {
                std::filesystem::create_directories(options.out);
                asset::saveImagePng(options.out / "frame.png", images.back());
                asset::saveImagePng(options.out / "ruido.png", heatmap);
                std::cout << "Capturas en " << options.out.string() << "\n";
            }
        }
        // --- La imagen final no es negra (DLSS/FSR 3 que no escriben la salida) ---
        bool black = false;
        {
            frame();
            asset::ImageRgba8 image;
            if (renderer.readSceneImage(image)) {
                double sum = 0.0;
                std::size_t lit = 0;
                const std::size_t count = image.pixels.size() / 4;
                for (std::size_t i = 0; i < count; ++i) {
                    const double y = 0.2126 * image.pixels[i * 4] + 0.7152 * image.pixels[i * 4 + 1] +
                                     0.0722 * image.pixels[i * 4 + 2];
                    sum += y;
                    if (y > 8.0) ++lit;
                }
                const double mean = count > 0 ? sum / static_cast<double>(count) : 0.0;
                const double lit_percent = count > 0 ? 100.0 * static_cast<double>(lit) / static_cast<double>(count) : 0.0;
                black = mean < 2.0 || lit_percent < 1.0;
                std::cout << "Imagen final: luminancia media " << mean << " /255, " << lit_percent
                          << " % de pixeles con luz" << (black ? " -> NEGRA" : "") << "\n";
                if (!options.out.empty()) {
                    std::filesystem::create_directories(options.out);
                    asset::saveImagePng(options.out / "final.png", image);
                }
            }
        }
        const bool ptrt_active = renderer.pathTracingRealtimeActive();
        renderer.waitIdle();
        renderer.shutdown();
        window.destroy();
        if (black) return 4;
        if (options.ptrt && !ptrt_active) return 6;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\n";
        return 1;
    }
    std::cout << "OK\n";
    return 0;
}
