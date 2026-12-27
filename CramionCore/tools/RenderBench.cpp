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
//                        [--lod-zoom [--skinned]] [--virtual 0|1] [--pixel-error E]
//                        [--ptrt] [--pt] [--bounces N] [--sun-angle grados]
//                        [--camera x,y,z,tx,ty,tz]
//                        [--psx [--psx-lines N] [--psx-fog desde,hasta] [--psx-crt X]]
//                        [--switch N]
//
// --psx dibuja con el pipeline PSX (RenderPipeline.h) y --switch N cambia N veces
// entre el realista y el PSX en marcha: cuenta el peor frame de cada cambio y
// comprueba que la imagen de cada uno vuelve a ser la misma. Codigo 7 si no.
//                        [--fire hoguera|antorcha|chimenea|humo|negro|coche|explosion|incendio]
//                        [--fire-wind m/s] [--fire-shots n,s] [--fire-check n]
//                        [--fire-set ajuste=valor,...] [--fire-count n] [--fire-quality 0..3]
//                        [--fire-test] [--fire-floor rugosidad] [--fire-freeze]
//
// --fire pone un fuego simulado de los de fabrica (FireVolumes) en el centro de una
// escena de exterior con una pared, una caja, una bola y unos postes, y anade su
// luz; "Fuego" dice cuantas celdas y cuanta memoria usa. --fire-shots guarda n
// capturas cada s segundos de juego (fuego_00.png...): como cambia.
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
// animados (drawCpuActors) en vez de los lotes de la GPU. Sin el, la esfera va
// por la geometria virtualizada si la GPU la admite; con --virtual 0, por los
// LODs de siempre (con sus fundidos). --pixel-error, el error que se le deja.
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
#include <fstream>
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
    int virtual_geometry = -1;  // --virtual: geometria virtualizada (-1 = la del motor)
    float pixel_error = 0.0f;   // --pixel-error: el suyo (0 = el del motor)
    std::string fire;           // --fire: un fuego de fabrica en el centro (hoguera, antorcha, chimenea, humo, negro, coche, explosion) o un incendio
    float fire_wind = 0.0f;     // --fire-wind: m/s hacia +X
    std::string fire_set;       // --fire-set turbulence=2,soot=0.1...: cambia ajustes del fuego
    int fire_check = 0;         // --fire-check n: medias de n lecturas de la rejilla, por alturas
    int fire_count = 1;         // --fire-count n: cuantos, uno al lado de otro
    int fire_quality = -2;      // --fire-quality: VulkanRenderer::setFireQuality (0 = sin simular)
    float fire_floor = 0.85f;   // --fire-floor: rugosidad del suelo (0.08 = asfalto mojado: la llama se refleja)
    bool fire_freeze = false;   // --fire-freeze: tras el calentamiento, el fuego se para (el ruido temporal es solo el de los rayos)
    bool fire_test = false;     // --fire-test: comprueba la simulacion con lo que se sabe de los fuegos de verdad (GpuFireVolume)
    int fire_shots = 0;         // --fire-shots n,s: n capturas cada s segundos de juego (en --out)
    float fire_every = 0.5f;
    bool has_camera = false;    // --camera: posicion y objetivo
    float camera[6] = {};
    bool psx = false;           // --psx: pipeline PSX
    gfx::PsxSettings psx_settings;
    int switches = 0;           // --switch: cambios de pipeline en marcha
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
        else if (a == "--virtual") o.virtual_geometry = std::atoi(next().c_str());
        else if (a == "--pixel-error") o.pixel_error = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--ptrt") o.ptrt = true;
        else if (a == "--pt") o.pt = true;
        else if (a == "--bounces") o.bounces = std::clamp(std::atoi(next().c_str()), 1, 16);
        else if (a == "--sun-angle") o.sun_angle = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--fire") o.fire = next();
        else if (a == "--fire-wind") o.fire_wind = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--fire-set") o.fire_set = next();
        else if (a == "--fire-check") o.fire_check = std::max(0, std::atoi(next().c_str()));
        else if (a == "--fire-count") o.fire_count = std::clamp(std::atoi(next().c_str()), 1, 24);
        else if (a == "--fire-quality") o.fire_quality = std::clamp(std::atoi(next().c_str()), -1, 3);
        else if (a == "--fire-test") o.fire_test = true;
        else if (a == "--fire-freeze") o.fire_freeze = true;
        else if (a == "--fire-floor") o.fire_floor = std::clamp(static_cast<float>(std::atof(next().c_str())), 0.02f, 1.0f);
        else if (a == "--fire-shots") {
            if (std::sscanf(next().c_str(), "%d,%f", &o.fire_shots, &o.fire_every) < 1) o.fire_shots = 0;
        }
        else if (a == "--camera") {
            o.has_camera = std::sscanf(next().c_str(), "%f,%f,%f,%f,%f,%f", &o.camera[0], &o.camera[1], &o.camera[2],
                                       &o.camera[3], &o.camera[4], &o.camera[5]) == 6;
        }
        else if (a == "--psx") o.psx = true;
        else if (a == "--psx-lines") o.psx_settings.lines = std::atoi(next().c_str());
        else if (a == "--psx-crt") o.psx_settings.crt = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--psx-fog") {
            std::sscanf(next().c_str(), "%f,%f", &o.psx_settings.fog_start, &o.psx_settings.fog_end);
        }
        else if (a == "--switch") o.switches = std::max(1, std::atoi(next().c_str()));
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

// Un tronco de `a` a `b`, mas fino en la punta y con la corteza irregular.
asset::ModelData trunk(const core::Vec3& a, const core::Vec3& b, float radius, const core::Vec4& color, const std::string& name) {
    MeshBuilder m;
    constexpr int kSides = 20;
    constexpr int kRings = 14;
    const core::Vec3 axis = core::normalize(b - a);
    const core::Vec3 u = core::normalize(core::cross(std::abs(axis.y) < 0.9f ? core::Vec3{0.0f, 1.0f, 0.0f} : core::Vec3{1.0f, 0.0f, 0.0f}, axis));
    const core::Vec3 v = core::cross(axis, u);
    const auto rough = [&](float turn, float along) {
        return radius * (1.0f - 0.25f * along) * (1.0f + 0.07f * std::sin(5.0f * turn + 9.0f * along) + 0.05f * std::sin(11.0f * turn - 17.0f * along + a.x * 40.0f));
    };
    for (int r = 0; r <= kRings; ++r) {
        const float along = static_cast<float>(r) / kRings;
        for (int s = 0; s <= kSides; ++s) {
            const float turn = 2.0f * kPi * static_cast<float>(s % kSides) / kSides;
            const core::Vec3 out = u * std::cos(turn) + v * std::sin(turn);
            m.vertex(a + (b - a) * along + out * rough(turn, along), out, {static_cast<float>(s) / kSides, along});
        }
    }
    const int stride = kSides + 1;
    for (int r = 0; r < kRings; ++r) {
        for (int s = 0; s < kSides; ++s) {
            const auto i0 = static_cast<std::uint32_t>(r * stride + s);
            const auto i1 = static_cast<std::uint32_t>((r + 1) * stride + s);
            m.quad(i0, i0 + 1, i1 + 1, i1);
        }
    }
    for (const float along : {0.0f, 1.0f}) {
        const core::Vec3 out = along > 0.5f ? axis : axis * -1.0f;
        const std::uint32_t middle = m.vertex(a + (b - a) * along, out, {0.5f, 0.5f});
        std::vector<std::uint32_t> rim;
        for (int s = 0; s < kSides; ++s) {
            const float turn = 2.0f * kPi * static_cast<float>(s) / kSides;
            rim.push_back(m.vertex(a + (b - a) * along + (u * std::cos(turn) + v * std::sin(turn)) * rough(turn, along), out, {0.5f, 0.5f}));
        }
        for (int s = 0; s < kSides; ++s) {
            const std::uint32_t p = rim[static_cast<std::size_t>(s)];
            const std::uint32_t q = rim[static_cast<std::size_t>((s + 1) % kSides)];
            for (const std::uint32_t i : {middle, along > 0.5f ? p : q, along > 0.5f ? q : p}) m.model.indices.push_back(i);
        }
    }
    return m.finish(name, color, 0.9f, 0.0f);
}

struct Trunk {
    core::Vec3 a{}, b{};
    float radius = 0.05f;
};
// La lena de la hoguera de --fire (y sus obstaculos).
std::vector<Trunk> campfireWood() {
    std::vector<Trunk> wood;
    for (int i = 0; i < 6; ++i) {
        const float turn = 2.0f * kPi * (static_cast<float>(i) + 0.25f * std::sin(static_cast<float>(i) * 2.7f)) / 6.0f;
        const float out = 0.40f + 0.05f * std::sin(static_cast<float>(i) * 4.1f);
        const core::Vec3 foot{out * std::cos(turn), 0.035f, out * std::sin(turn)};
        const float lean = turn + 2.6f;
        const core::Vec3 tip{0.09f * std::cos(lean), 0.40f + 0.06f * std::sin(static_cast<float>(i) * 1.9f), 0.09f * std::sin(lean)};
        wood.push_back({foot, tip, 0.045f + 0.012f * std::sin(static_cast<float>(i) * 3.3f)});
    }
    wood.push_back({core::Vec3{-0.36f, 0.06f, 0.10f}, core::Vec3{0.33f, 0.07f, 0.17f}, 0.06f});
    wood.push_back({core::Vec3{-0.12f, 0.055f, -0.34f}, core::Vec3{0.10f, 0.06f, 0.30f}, 0.05f});
    return wood;
}

// Un numero de --fire-set.
float fireSetting(const Options& options, const std::string& name, float fallback) {
    const std::string all = "," + options.fire_set;
    const std::size_t at = all.find("," + name + "=");
    return at == std::string::npos ? fallback : static_cast<float>(std::atof(all.c_str() + at + name.size() + 2));
}

// Un incendio quieto (--fire incendio), como los del componente Fire: un frente que avanza
// en anillo, abierto por un lado, y dentro lo que ya ha ardido, que humea.
gfx::FireZone benchZone(const Options& options) {
    constexpr int kCells = 240;
    constexpr float kSide = 60.0f;
    const float radius = fireSetting(options, "radius", 11.0f);
    const float thick = fireSetting(options, "thick", 5.0f);
    const float hill = fireSetting(options, "hill", 0.0f);
    static std::shared_ptr<const std::vector<std::uint8_t>> cells;
    static std::shared_ptr<const std::vector<float>> heights;
    if (!cells) {
        const auto count = static_cast<std::size_t>(kCells) * kCells;
        std::vector<float> heat(count);
        std::vector<float> smoke(count);
        std::vector<float> burnt(count);
        auto ground = std::make_shared<std::vector<float>>(count);
        for (int row = 0; row < kCells; ++row) {
            for (int col = 0; col < kCells; ++col) {
                const float x = (static_cast<float>(col) + 0.5f) * kSide / kCells - 0.5f * kSide;
                const float z = (static_cast<float>(row) + 0.5f) * kSide / kCells - 0.5f * kSide;
                const float turn = std::atan2(z, x);
                const float edge = radius * (1.0f + 0.13f * std::sin(3.0f * turn + 0.7f) + 0.07f * std::sin(7.0f * turn + 2.1f) + 0.04f * std::sin(17.0f * turn));
                const float inside = edge - std::sqrt(x * x + z * z);  // m por detras del frente
                const auto i = static_cast<std::size_t>(row) * kCells + static_cast<std::size_t>(col);
                const float patch = 0.75f + 0.25f * std::sin(1.3f * x + 0.8f * std::sin(0.9f * z)) * std::sin(1.1f * z + 0.4f);
                const float open = std::clamp(0.5f + 1.4f * std::sin(turn + 0.4f), 0.0f, 1.0f);
                const float front = std::clamp(inside / 0.6f, 0.0f, 1.0f) * std::clamp((thick - inside) / (0.6f * thick), 0.0f, 1.0f);
                heat[i] = front * patch * open;
                burnt[i] = std::clamp(inside / 1.5f, 0.0f, 1.0f);
                smoke[i] = std::max(heat[i], inside > 0.0f ? 0.25f * open : 0.0f);
                (*ground)[i] = hill * std::sin(0.11f * x) * std::cos(0.09f * z);
            }
        }
        auto bytes = std::make_shared<std::vector<std::uint8_t>>(count * 4);
        const auto byte = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        for (std::size_t i = 0; i < count; ++i) {
            (*bytes)[4 * i] = byte(burnt[i]);
            (*bytes)[4 * i + 1] = byte(heat[i]);
            (*bytes)[4 * i + 2] = byte(smoke[i]);
            (*bytes)[4 * i + 3] = byte(smoke[i]);
        }
        cells = std::move(bytes);
        heights = std::move(ground);
    }
    gfx::FireZone zone;
    zone.origin = core::Vec3{-0.5f * kSide, 0.0f, -0.5f * kSide};
    zone.size = kSide;
    zone.resolution = kCells;
    zone.cells = cells;
    zone.heights = heights;
    zone.ground_min = -std::abs(hill);
    zone.ground_max = std::abs(hill);
    zone.flame_height = fireSetting(options, "tall", 3.0f);
    zone.flame_intensity = fireSetting(options, "flame_intensity", 1.0f);
    zone.smoke_height = fireSetting(options, "smoke_height", 55.0f);
    zone.smoke_density = fireSetting(options, "smoke_density", 1.0f);
    zone.smoke_rise = fireSetting(options, "smoke_rise", 3.5f);
    const float shade = fireSetting(options, "smoke_color", 0.40f);
    zone.smoke_color = core::Vec3{1.05f * shade, shade, 0.95f * shade};
    zone.wind = core::Vec2{options.fire_wind, 0.0f};
    return zone;
}

// --- El fuego de --fire ---
gfx::FireVolumeDesc benchFire(const Options& options) {
    static constexpr std::array<const char*, 7> kNames = {"hoguera", "antorcha", "chimenea", "humo", "negro", "coche", "explosion"};
    auto kind = gfx::FirePreset::Campfire;
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        if (options.fire == kNames[i]) kind = static_cast<gfx::FirePreset>(i);
    }
    gfx::FireVolumeDesc d = gfx::FireVolumes::preset(kind);
    d.id = 1;
    if (options.fire == "incendio") {
        d.size = core::Vec3{16.0f, 24.0f, 16.0f};  // (solo para la escena: va con setFireZones)
        return d;
    }
    d.wind = core::Vec3{options.fire_wind, 0.0f, 0.0f};
    if (kind == gfx::FirePreset::Campfire) {
        for (const Trunk& t : campfireWood()) {
            gfx::FireShape& s = d.shapes.emplace_back();
            s.type = gfx::FireShape::Type::Capsule;
            s.a = t.a;
            s.b = t.b;
            s.radius = 0.85f * t.radius;
        }
    }
    if (kind == gfx::FirePreset::Torch) d.position = core::Vec3{0.0f, 1.7f, 0.0f};
    if (kind == gfx::FirePreset::ChimneySmoke) d.position = core::Vec3{0.0f, 5.0f, 0.0f};
    if (kind == gfx::FirePreset::Car) d.position = core::Vec3{0.0f, 0.5f, 0.0f};
    if (kind == gfx::FirePreset::Explosion) d.position = core::Vec3{0.0f, 1.0f, 0.0f};
    const std::pair<const char*, float*> numbers[] = {
        {"flame", &d.flame}, {"smoke_source", &d.smoke_source}, {"smoke_heat", &d.smoke_heat}, {"exit_speed", &d.exit_speed},
        {"blast", &d.blast}, {"tall", &d.flame_height}, {"flame_intensity", &d.flame_intensity}, {"flame_opacity", &d.flame_opacity},
        {"flame_temperature", &d.flame_temperature}, {"flame_life", &d.flame_life}, {"expansion", &d.expansion}, {"soot", &d.soot},
        {"smoke_density", &d.smoke_density}, {"smoke_life", &d.smoke_life}, {"ember", &d.ember}, {"buoyancy", &d.buoyancy},
        {"cooling", &d.cooling}, {"turbulence", &d.turbulence}, {"swirl", &d.swirl}, {"detail", &d.detail}, {"quality", &d.quality},
        {"width", &d.size.x}, {"height", &d.size.y}, {"depth", &d.size.z}, {"radius", &d.source_size.x}, {"thick", &d.source_size.y},
        {"radius_z", &d.source_size.z}, {"smoke_color", &d.smoke_color.x}};
    for (std::size_t from = 0; from < options.fire_set.size();) {
        const std::size_t end = std::min(options.fire_set.find(',', from), options.fire_set.size());
        const std::string item = options.fire_set.substr(from, end - from);
        const std::size_t equal = item.find('=');
        for (const auto& [name, value] : numbers) {
            if (equal != std::string::npos && item.compare(0, equal, name) == 0) *value = static_cast<float>(std::atof(item.c_str() + equal + 1));
        }
        if (item.rfind("smoke_color", 0) == 0) d.smoke_color.y = d.smoke_color.z = d.smoke_color.x;
        if (item.rfind("width", 0) == 0) d.size.z = d.size.x;
        if (item.rfind("radius=", 0) == 0) d.source_size.z = d.source_size.x;
        from = end + 1;
    }
    gfx::FireVolumes::fitWind(d);  // el viento se lleva el humo: la caja va con el
    return d;
}

// Lo que hay en la rejilla del fuego, por alturas: con que comparar las medidas de
// fuegos de verdad (la altura de la llama y a que velocidad sube).
struct FireProfile {
    static constexpr int kRows = 14;
    std::array<double, kRows> speed{}, peak{}, heat{}, flame{}, smoke{}, area{};
    double flame_height = 0.0, flame_most = 0.0, sideways = 0.0, leak = 0.0, moved = 0.0;
    int samples = 0;

    void add(const gfx::FireVolumes::Snapshot& s) {
        const int nx = s.cells[0], ny = s.cells[1], nz = s.cells[2];
        const auto face = [&](int x, int y, int z) -> const core::Vec4& {
            return s.velocity[static_cast<std::size_t>(x + nx * (y + ny * z))];
        };
        double top = 0.0, error = 0.0, flow = 0.0;
        for (int z = 1; z + 1 < nz; ++z) {
            for (int y = 0; y + 1 < ny; ++y) {
                for (int x = 1; x + 1 < nx; ++x) {
                    const core::Vec4& v = face(x, y, z);
                    const double out = face(x + 1, y, z).x - v.x + face(x, y + 1, z).y - v.y + face(x, y, z + 1).z - v.z;
                    error += std::abs(out);
                    flow += std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
                    const int row = std::min(y * kRows / ny, kRows - 1);
                    peak[static_cast<std::size_t>(row)] = std::max(peak[static_cast<std::size_t>(row)], static_cast<double>(v.y));
                }
            }
        }
        leak += error / std::max(flow, 1e-9);
        moved += flow / (3.0 * nx * ny * nz);
        double sum_x = 0.0, sum = 0.0;
        std::array<double, kRows> hot{}, hot_speed{};
        const double fine = 0.5 * s.cell;
        const int fx = nx * 2, fy = ny * 2, fz = nz * 2;
        for (int z = 0; z < fz; ++z) {
            for (int y = 0; y < fy; ++y) {
                for (int x = 0; x < fx; ++x) {
                    const core::Vec4& c = s.scalars[static_cast<std::size_t>(x + fx * (y + fy * z))];
                    const auto row = static_cast<std::size_t>(std::min(y * kRows / fy, kRows - 1));
                    heat[row] = std::max(heat[row], static_cast<double>(c.x));
                    flame[row] = std::max(flame[row], static_cast<double>(c.z));
                    smoke[row] += c.y * fine * fine * fine;
                    if (c.x > 0.2f) {
                        hot[row] += c.x;
                        hot_speed[row] += c.x * face(x / 2, y / 2, z / 2).y;
                    }
                    if (c.z > 0.12f) {
                        top = std::max(top, (y + 1) * fine);
                        area[row] += fine * fine * fine;
                        sum_x += (x + 0.5) * fine - 0.5 * nx * s.cell;
                        sum += 1.0;
                    }
                }
            }
        }
        for (std::size_t r = 0; r < kRows; ++r) speed[r] += hot[r] > 0.0 ? hot_speed[r] / hot[r] : 0.0;
        flame_height += top;
        flame_most = std::max(flame_most, top);
        sideways += sum > 0.0 ? std::abs(sum_x / sum) : 0.0;
        ++samples;
    }
    void print(float height) const {
        const double n = std::max(samples, 1);
        std::cout << "Rejilla del fuego (" << samples << " lecturas): llama de " << flame_height / n << " m de media, " << flame_most
                  << " m como mucho; se aparta " << sideways / n << " m; divergencia " << 100.0 * leak / n << " % del caudal; velocidad media "
                  << moved / n << " m/s\n    altura  sube(m/s)  maxima  calor  llama  humo(m3)  volumen de llama(l)\n";
        for (int r = kRows - 1; r >= 0; --r) {
            const auto i = static_cast<std::size_t>(r);
            char line[160];
            std::snprintf(line, sizeof(line), "    %6.2f  %9.2f  %6.2f  %5.2f  %5.2f  %8.4f  %8.2f\n", (r + 0.5) * height / kRows, speed[i] / n, peak[i],
                          heat[i], flame[i], smoke[i] / n, 1000.0 * area[i] / n);
            std::cout << line;
        }
    }
};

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

    // La jerarquia de la geometria virtualizada se construye en segundo plano.
    set_lods(true);
    frame(distance_at(0));
    for (int i = 0; i < 1800 && renderer.virtualGeometryStats().pending > 0; ++i) frame(distance_at(0));
    const bool clusters = renderer.virtualGeometryStats().meshes > 0;
    if (clusters) {
        std::cout << "Geometria virtualizada: cada trozo de la esfera elige su detalle (sin fundidos)\n";
        switch_distance = 9.0f;  // (no hay un cambio de nivel del modelo: a media distancia)
    }

    // --- Prueba: la distancia del primer cambio de nivel, alejandose ---
    for (int i = 0; i < 60; ++i) frame(distance_at(0));
    for (int i = 0; i < kSteps && switch_distance == 0.0f; ++i) {
        frame(distance_at(i));
        if (renderer.lodFadeCount() > 0) switch_distance = distance_at(i);
    }
    const int total_frames = switch_distance > 0.0f ? kFrames + kOscillation : kFrames;
    if (switch_distance > 0.0f) {
        std::cout << (clusters ? "Vaiven a " : "Primer cambio de nivel a ") << std::setprecision(3) << switch_distance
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
    // Lo dibujado: con la geometria virtualizada, lo que cuenta la GPU (de hace un
    // frame o dos: aun con la camara de la entrada).
    const auto drawn_triangles = [&] {
        return clusters ? renderer.virtualGeometryStats().view.triangles : renderer.lodTriangles();
    };
    std::uint64_t last_triangles = drawn_triangles();
    std::uint64_t fewest = last_triangles;
    std::uint64_t most = last_triangles;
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
        const std::uint64_t triangles = drawn_triangles();
        fewest = std::min(fewest, triangles);
        most = std::max(most, triangles);
        if (triangles != last_triangles) {
            ++changes;
            // (Con la geometria virtualizada cambia algo en casi todos los frames.)
            if ((clusters ? i % 40 == 0 : changes <= 24) && !oscillating) {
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
    if (clusters) std::cout << "Triangulos dibujados: de " << most << " a " << fewest << "\n";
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
        if (options.virtual_geometry >= 0) graphics.virtual_geometry = options.virtual_geometry != 0;
        if (options.pixel_error > 0.0f) graphics.virtual_pixel_error = options.pixel_error;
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
        renderer.setPsxSettings(options.psx_settings);
        if (options.psx) renderer.setRenderPipeline(gfx::RenderPipeline::Psx, true);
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
        } else if (!options.fire.empty()) {
        const float r = std::max(benchFire(options).size.x * 0.5f, 1.2f);  // todo a la medida del fuego
        const core::Vec4 ground = options.fire_floor < 0.4f ? core::Vec4{0.05f, 0.05f, 0.052f, 1.0f} : core::Vec4{0.42f, 0.38f, 0.33f, 1.0f};
        add(box({150.0f, 0.05f, 150.0f}, ground, options.fire_floor, 0.0f, "Suelo"),
            core::translate(core::Vec3{0.0f, -0.05f, 0.0f}));
        add(box({2.2f * r, 0.9f * r, 0.08f * r}, {0.62f, 0.60f, 0.57f, 1.0f}, 0.8f, 0.0f, "Pared"),
            core::translate(core::Vec3{-0.6f * r, 0.9f * r, -2.2f * r}));
        add(box({0.28f * r, 0.28f * r, 0.28f * r}, {0.65f, 0.32f, 0.22f, 1.0f}, 0.6f, 0.0f, "Caja"),
            core::translate(core::Vec3{1.35f * r, 0.28f * r, 0.35f * r}));
        add(sphere(0.32f * r, 48, 24, {0.75f, 0.75f, 0.78f, 1.0f}, 0.35f, 0.0f, "Bola"),
            core::translate(core::Vec3{-1.25f * r, 0.32f * r, 0.45f * r}));
        if (options.fire == "hoguera") {
            for (const Trunk& t : campfireWood()) {
                add(trunk(t.a, t.b, t.radius, {0.10f, 0.075f, 0.055f, 1.0f}, "Tronco"), core::Mat4::identity());
            }
            for (int i = 0; i < 13; ++i) {
                const float turn = 2.0f * kPi * static_cast<float>(i) / 13.0f;
                const float stone = 0.075f + 0.022f * std::sin(static_cast<float>(i) * 5.1f);
                add(sphere(stone, 24, 12, {0.24f, 0.23f, 0.22f, 1.0f}, 0.85f, 0.0f, "Piedra"),
                    core::translate(core::Vec3{0.60f * std::cos(turn), 0.55f * stone, 0.60f * std::sin(turn)}));
            }
        } else if (options.fire == "antorcha") {
            add(trunk({0.0f, 1.68f, 0.0f}, {0.03f, 0.55f, 0.05f}, 0.035f, {0.16f, 0.10f, 0.06f, 1.0f}, "Mango"), core::Mat4::identity());
        } else if (options.fire == "humo") {
            add(box({0.45f, 2.4f, 0.45f}, {0.45f, 0.20f, 0.14f, 1.0f}, 0.85f, 0.0f, "Chimenea"), core::translate(core::Vec3{0.0f, 2.4f, 0.0f}));
        } else if (options.fire == "coche") {
            add(box({0.85f, 0.32f, 2.1f}, {0.06f, 0.06f, 0.065f, 1.0f}, 0.45f, 0.3f, "Carroceria"), core::translate(core::Vec3{0.0f, 0.62f, 0.0f}));
            add(box({0.70f, 0.25f, 1.05f}, {0.05f, 0.05f, 0.05f, 1.0f}, 0.5f, 0.2f, "Techo"), core::translate(core::Vec3{0.0f, 1.18f, -0.15f}));
            for (int i = 0; i < 4; ++i) {
                const float x = (i & 1) != 0 ? 0.78f : -0.78f;
                const float z = (i & 2) != 0 ? 1.25f : -1.25f;
                add(trunk({x - 0.11f, 0.32f, z}, {x + 0.11f, 0.32f, z}, 0.33f, {0.03f, 0.03f, 0.03f, 1.0f}, "Rueda"), core::Mat4::identity());
            }
        }
        // (El poste del medio taparia lo que se mira: solo los de los lados.)
        for (int i = 0; i < 3; i += 2) {
            add(box({0.03f * r, 1.1f * r, 0.03f * r}, {0.25f, 0.24f, 0.23f, 1.0f}, 0.6f, 0.0f, "Poste"),
                core::translate(core::Vec3{(-0.9f + 0.9f * static_cast<float>(i)) * r, 1.1f * r, (0.8f - 0.75f * static_cast<float>(i)) * r}));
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
        const core::Vec3 fire_size = options.fire.empty() ? core::Vec3{} : benchFire(options).size;
        const core::Vec3 fire_place = options.fire.empty() ? core::Vec3{} : benchFire(options).position;
        const core::Vec3 camera_home = options.has_camera
                                           ? core::Vec3{options.camera[0], options.camera[1], options.camera[2]}
                                       : !options.fire.empty()
                                           ? core::Vec3{0.25f * fire_size.x, fire_place.y + 0.35f * fire_size.y, 0.25f * fire_size.y + 1.1f * fire_size.x}
                                       : demo_entry != nullptr ? demo_entry->camera
                                       : options.far_scene          ? core::Vec3{0.0f, 1.8f, 8.0f}
                                                              : core::Vec3{0.4f, 2.1f, 6.2f};
        const core::Vec3 camera_target = options.has_camera
                                             ? core::Vec3{options.camera[3], options.camera[4], options.camera[5]}
                                         : !options.fire.empty() ? core::Vec3{0.0f, fire_place.y + 0.22f * fire_size.y, 0.0f}
                                         : demo_entry != nullptr ? demo_entry->target
                                         : options.far_scene          ? core::Vec3{0.0f, 0.6f, -40.0f}
                                                                : core::Vec3{0.0f, 0.8f, 0.0f};
        if (options.has_camera || !options.fire.empty()) scene.placeCamera(camera_home, camera_target);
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
        int fire_frame = 0;
        bool fire_off = false;
        float fire_delta = 1.0f / 60.0f;  // s de juego por cuadro del fuego (0 = parado)
        std::vector<gfx::FireVolumes::Lamp> fire_light(static_cast<std::size_t>(options.fire_count));
        if (options.fire_quality >= -1) renderer.setFireQuality(options.fire_quality);
        const std::size_t own_points = scene.lights().points.size();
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
            if (options.fire == "incendio") {
                gfx::FireZone zone = benchZone(options);
                zone.delta = fire_delta;
                renderer.setFireZones({zone});
                // Sus luces, como las del componente Fire.
                scene.lights().points.resize(own_points);
                const float seconds = static_cast<float>(++fire_frame) / 60.0f;
                for (int i = 0; i < 4; ++i) {
                    const float k = 1.731f * static_cast<float>(i);
                    const float turn = 0.3f + 0.85f * static_cast<float>(i);
                    scene::PointLight lamp;
                    lamp.position = core::Vec3{9.0f * std::cos(turn), 0.8f * zone.flame_height, 9.0f * std::sin(turn)};
                    lamp.color = core::Vec3{1.0f, 0.45f, 0.14f};
                    lamp.intensity = 24.0f * (0.85f + 0.12f * std::sin(seconds * 9.1f + k));
                    lamp.range = 28.0f;
                    lamp.source_radius = 0.5f;
                    scene.lights().points.push_back(lamp);
                }
            } else if (fire_off) {
                scene.lights().points.resize(own_points);
                renderer.setFireVolumes({});
            } else if (!options.fire.empty()) {
                gfx::FireVolumeDesc fire = benchFire(options);
                fire.delta = fire_delta;
                if (options.fire == "explosion") {
                    // Una cada cinco segundos.
                    const float t = std::fmod(static_cast<float>(fire_frame) / 60.0f, 5.0f);
                    fire.flame = t < 0.10f ? 1.0f : 0.0f;
                    fire.blast = t < 0.32f ? fire.blast : 0.0f;
                }
                ++fire_frame;
                scene.lights().points.resize(own_points);
                std::vector<gfx::FireVolumeDesc> fires;
                for (int n = 0; n < options.fire_count; ++n) {
                    gfx::FireVolumeDesc& one = fires.emplace_back(fire);
                    one.id = static_cast<std::uint64_t>(n) + 1;
                    one.seed = 0.37f * static_cast<float>(n);
                    const core::Vec3 aside{(static_cast<float>(n) - 0.5f * static_cast<float>(options.fire_count - 1)) * 1.1f * fire.size.x, 0.0f, 0.0f};
                    one.position = one.position + aside;
                    for (gfx::FireShape& s : one.shapes) {
                        s.a = s.a + aside;
                        s.b = s.b + aside;
                    }
                    // La luz de la llama, como la pone el componente FireVolume.
                    scene::PointLight lamp;
                    gfx::FireVolumes::Emission emission;
                    const bool known = renderer.fireVolumeEmission(one.id, emission);
                    if (gfx::FireVolumes::lamp(known ? &emission : nullptr, one, static_cast<float>(fire_frame) / 60.0f, 1.0f / 60.0f,
                                               fire_light[static_cast<std::size_t>(n)], lamp)) {
                        scene.lights().points.push_back(lamp);
                    }
                }
                renderer.setFireVolumes(std::move(fires));
            }
            renderer.drawFrame(scene);
        };
        // Con geometria virtualizada, el calentamiento empieza con las jerarquias listas.
        // (Sin mallas grandes, ni un frame de mas: la misma imagen, ruido incluido.)
        int warm = std::min(options.warmup, 1);
        for (int i = 0; i < warm; ++i) frame();
        if (renderer.virtualGeometryStats().pending > 0) {
            for (int i = 0; i < 6000 && renderer.virtualGeometryStats().pending > 0; ++i) frame();
            warm = 0;
        }
        for (int i = warm; i < options.warmup; ++i) frame();
        if (options.fire_freeze) {
            fire_delta = 0.0f;
            renderer.setFrameDeltaOverride(0.0f);
            for (int i = 0; i < 30; ++i) frame();
        }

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
        std::cout << "Pipeline: " << gfx::renderPipelineName(renderer.renderPipeline()) << "\n";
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

        if (!options.fire.empty()) {
            const gfx::FireVolumes::Stats& stats = renderer.fireVolumeStats();
            std::cout << "Fuego: " << stats.drawn << " a la vista, " << stats.simulated << " simulados, " << stats.cells
                      << " celdas, " << static_cast<double>(stats.memory_bytes) / (1024.0 * 1024.0) << " MB, " << stats.steps
                      << " pasos en el ultimo cuadro; exposicion " << renderer.currentExposure() << "\n";
            if (options.fire_check > 0) {
                FireProfile profile;
                gfx::FireVolumes::Snapshot grid;
                // (Los de un incendio los pone FireVolumes: el primero y su alfombra de llamas.)
                const std::uint64_t id = options.fire != "incendio"                        ? 1
                                         : fireSetting(options, "carpet", 0.0f) > 0.0f ? 1ull << 63
                                                                                       : (1ull << 62) + 1;
                for (int i = 0; i < options.fire_check; ++i) {
                    for (int k = 0; k < 9; ++k) frame();
                    if (renderer.readFireVolume(id, grid)) profile.add(grid);
                }
                profile.print(static_cast<float>(grid.cells[1]) * grid.cell);
                if (!options.out.empty()) {
                    // La ultima, entera: 3 enteros, la celda y los vec4 de velocidad y de lo que se ve.
                    std::filesystem::create_directories(options.out);
                    std::ofstream raw(options.out / "rejilla.bin", std::ios::binary);
                    raw.write(reinterpret_cast<const char*>(grid.cells.data()), sizeof(grid.cells));
                    raw.write(reinterpret_cast<const char*>(&grid.cell), sizeof(grid.cell));
                    for (const std::vector<core::Vec4>* part : {&grid.velocity, &grid.scalars, &grid.light}) {
                        raw.write(reinterpret_cast<const char*>(part->data()), static_cast<std::streamsize>(part->size() * sizeof(core::Vec4)));
                    }
                }
            }
            for (int shot = 0; shot < options.fire_shots && !options.out.empty(); ++shot) {
                for (int i = 0; i < std::max(static_cast<int>(options.fire_every * 60.0f), 1); ++i) frame();
                asset::ImageRgba8 image;
                if (!renderer.readSceneImage(image)) continue;
                std::filesystem::create_directories(options.out);
                char name[32];
                std::snprintf(name, sizeof(name), "fuego_%02d.png", shot);
                asset::saveImagePng(options.out / name, image);
            }
        }
        // --- Cambio de pipeline en marcha ---
        bool switch_failed = false;
        if (options.switches > 0) {
            constexpr std::array<gfx::RenderPipeline, 2> kPipelines = {gfx::RenderPipeline::Realistic, gfx::RenderPipeline::Psx};
            const auto difference = [](const asset::ImageRgba8& a, const asset::ImageRgba8& b) {
                if (a.pixels.empty() || a.pixels.size() != b.pixels.size()) return 255.0;
                double sum = 0.0;
                for (std::size_t i = 0; i < a.pixels.size(); ++i) {
                    sum += std::abs(static_cast<int>(a.pixels[i]) - static_cast<int>(b.pixels[i]));
                }
                return sum / static_cast<double>(a.pixels.size());
            };
            std::array<asset::ImageRgba8, 2> first;
            std::array<asset::ImageRgba8, 2> last;
            std::array<std::string, 2> size;
            for (int i = 0; i <= options.switches; ++i) {
                const std::size_t current = static_cast<std::size_t>((options.psx ? 1 : 0) + i) % 2;
                // Como en un juego: se pide en cada frame y, mientras sus shaders se
                // compilan en segundo plano, se sigue dibujando con el de antes.
                double worst = 0.0;
                int waited = 0;
                const auto asked = std::chrono::steady_clock::now();
                double ready_ms = 0.0;
                for (int f = 0; f < std::max(options.warmup, 8);) {
                    const auto began = std::chrono::steady_clock::now();
                    renderer.setRenderPipeline(kPipelines[current]);
                    if (renderer.renderPipelinePending()) {
                        ++waited;
                    } else if (f++ == 0) {
                        ready_ms = std::chrono::duration<double, std::milli>(began - asked).count();
                        // La primera tambien sale de un corte, como las demas.
                        if (i == 0) renderer.invalidateHistory();
                    }
                    frame();
                    worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
                }
                asset::ImageRgba8 image;
                renderer.readSceneImage(image);
                size[current] = std::to_string(renderer.renderExtent().width) + "x" + std::to_string(renderer.renderExtent().height);
                std::cout << "Cambio " << i << ": " << gfx::renderPipelineName(kPipelines[current]) << " (" << size[current]
                          << "), peor frame " << worst << " ms, " << waited << " frames con el de antes (" << ready_ms << " ms)\n";
                if (first[current].pixels.empty()) first[current] = image;
                last[current] = std::move(image);
            }
            const double realistic = difference(first[0], last[0]);
            const double psx = difference(first[1], last[1]);
            const double between = difference(last[0], last[1]);
            switch_failed = realistic > 1.0 || psx > 1.0 || between < 1.0;
            std::cout << "Tras " << options.switches << " cambios: el realista difiere " << realistic << " /255 del primero, el PSX "
                      << psx << "; entre los dos, " << between << " -> " << (switch_failed ? "FALLA" : "OK") << "\n";
            if (!options.out.empty()) {
                std::filesystem::create_directories(options.out);
                for (std::size_t p = 0; p < 2; ++p) {
                    if (last[p].pixels.empty()) continue;
                    const std::string name = std::string("cambio_") + gfx::renderPipelineName(kPipelines[p]);
                    asset::saveImagePng(options.out / (name + "_antes.png"), first[p]);
                    asset::saveImagePng(options.out / (name + ".png"), last[p]);
                }
            }
        }
        if (const auto stats = renderer.virtualGeometryStats(); stats.meshes > 0) {
            std::cout << "Geometria virtualizada: " << stats.view.triangles << " triangulos dibujados de "
                      << stats.view.source_triangles << ", " << stats.view.instances << " objetos, " << stats.view.clusters
                      << " clusteres (" << stats.view.clusters_occluded << " tapados), " << (stats.mesh_bytes >> 20)
                      << " MB de jerarquias\n";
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
        // --- La simulacion del fuego, contra lo que se mide en los de verdad ---
        int fire_failures = 0;
        if (options.fire_test && options.fire == "hoguera") {
            const auto check = [&](bool good, const std::string& what) {
                std::cout << (good ? "  ok   " : "  FALLO ") << what << "\n";
                if (!good) ++fire_failures;
            };
            const auto fire_passes = [&] {
                double ms = 0.0;
                for (const gfx::GpuTiming& t : renderer.gpuProfiler().lastTimings()) {
                    if (t.name.starts_with("Fuego")) ms += t.milliseconds;
                }
                return ms;
            };
            std::cout << "Prueba del fuego simulado\n";
            FireProfile profile;
            gfx::FireVolumes::Snapshot grid;
            bool finite = true;
            for (int i = 0; i < 24; ++i) {
                for (int k = 0; k < 7; ++k) frame();
                if (!renderer.readFireVolume(1, grid)) continue;
                profile.add(grid);
                for (const core::Vec4& v : grid.velocity) finite = finite && std::isfinite(v.x + v.y + v.z);
                for (const core::Vec4& v : grid.scalars) finite = finite && std::isfinite(v.x + v.y + v.z + v.w) && v.x >= 0.0f && v.y >= 0.0f;
            }
            const double tall = benchFire(options).flame_height;
            const double n = std::max(profile.samples, 1);
            const double fastest = *std::ranges::max_element(profile.peak);
            const double leak = 100.0 * profile.leak / n;
            char text[200];
            check(profile.samples == 24 && renderer.fireSimulated(), "se simula y se puede leer");
            check(finite, "todo son numeros");
            std::snprintf(text, sizeof(text), "la llama mide lo que se pide: %.2f m de media (se piden %.2f)", profile.flame_height / n, tall);
            check(profile.flame_height / n > 0.6 * tall && profile.flame_height / n < 1.7 * tall, text);
            // El gas de una llama sube a unos 6,8 x raiz(altura) m/s (McCaffrey); al borde, menos.
            const double real = 6.8 * std::sqrt(tall);
            std::snprintf(text, sizeof(text), "sube como una de verdad: %.1f m/s en el centro (una de esa altura, hasta %.1f)", fastest, real);
            check(fastest > 0.3 * real && fastest < 1.5 * real, text);
            std::snprintf(text, sizeof(text), "el aire no se pierde: divergencia del %.2f %% del caudal", leak);
            check(leak < 2.0, text);
            gfx::FireVolumes::Emission light;
            check(renderer.fireVolumeEmission(1, light) && light.color.x > light.color.z && light.position.y > 0.1f && light.position.y < 2.0f * static_cast<float>(tall),
                  "alumbra, calida y desde la llama");
            check(fire_passes() > 0.0 && renderer.fireVolumeStats().drawn == 1, "se dibuja");
            // Sin fuego en la escena no queda nada: ni pasadas ni memoria.
            fire_off = true;
            for (int i = 0; i < 12; ++i) frame();
            check(fire_passes() == 0.0, "sin fuego, ninguna pasada en la GPU");
            // (Se suelta a los seis segundos: aqui, diez de golpe.)
            renderer.setFrameDeltaOverride(0.5f);
            for (int i = 0; i < 20; ++i) frame();
            renderer.setFrameDeltaOverride(-1.0f);
            check(renderer.fireVolumeStats().memory_bytes == 0 && !renderer.readFireVolume(1, grid), "y su memoria se suelta");
            fire_off = false;
            // Sin simular (calidad Baja): el dibujo de siempre.
            renderer.setFireQuality(0);
            for (int i = 0; i < 4; ++i) frame();
            check(!renderer.fireSimulated() && renderer.fireVolumeStats().simulated == 0, "en Baja no se simula");
            renderer.setFireQuality(-1);
            for (int i = 0; i < 30; ++i) frame();
            check(renderer.fireSimulated() && renderer.fireVolumeStats().simulated == 1, "y al subir la calidad, otra vez");
            std::cout << (fire_failures == 0 ? "Fuego simulado: bien\n" : "Fuego simulado: MAL\n");
        }

        const bool ptrt_active = renderer.pathTracingRealtimeActive();
        renderer.waitIdle();
        renderer.shutdown();
        window.destroy();
        if (fire_failures > 0) return 7;
        if (black) return 4;
        if (switch_failed) return 7;
        if (options.ptrt && !ptrt_active) return 6;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\n";
        return 1;
    }
    std::cout << "OK\n";
    return 0;
}
