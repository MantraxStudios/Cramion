// Banco de la geometria virtualizada (VirtualGeometry.h), sin ventana visible: una
// roca de varios millones de triangulos hecha por codigo, repetida muchas veces, y
// lo que cuesta dibujarla
//
//   completa      la malla original de cada copia (sin LODs), con el recorte de
//                 siempre en la GPU: la referencia de la imagen;
//   LODs          los LODs automaticos de siempre (uno para todo el objeto);
//   virtualizada  cada trozo con su detalle.
//
// De cada una: FPS, tiempo de GPU (total, geometria y sombras), triangulos y la
// diferencia de su imagen con la completa.
//
//   cramion_virtual_bench [--triangles M] [--copies N] [--width W] [--height H]
//                         [--frames N] [--warmup N] [--pixel-error E] [--rt 0|1]
//                         [--upscaler off|taa] [--no-full] [--no-validation]
//                         [--out carpeta] [--camera x,y,z,tx,ty,tz]
//                         [--flight | --holes | --shadows | --churn | --curve]
//
// --flight  la camara avanza entre las rocas y se compara cada frame con el mismo
//           de la malla completa: lo que cambia de un frame al siguiente que en la
//           completa no cambia es un salto de detalle. Codigo 7 si la virtualizada
//           salta mas que los LODs. Y a saltos, con oclusion y sin ella: la misma
//           imagen pixel a pixel (codigo 6 si no).
// --holes   una sola roca, verde, desde muchos sitios, distancias y errores: ningun
//           pixel de dentro de su silueta puede dejar ver lo de detras. Tambien con
//           la oclusion apagada, a mitad de escala y en espejo. Codigo 5 si hay alguno.
// --shadows las rocas no se ven y solo hacen sombra, desde muchos sitios y con el sol a
//           muchas alturas: dentro de la sombra que dan los LODs no puede quedar una mota
//           de luz, ni una mancha oscura lejos de ella. Codigo 8 si hay alguna.
// --churn   encender y apagar, cambiar el error, quitar y poner modelos con la GPU en
//           marcha (con las capas de validacion): que nada se rompa.
// --curve   sin GPU: cuantos triangulos deja la jerarquia segun el error que se
//           admite, y cuantos los LODs de siempre con ese mismo error.
// Codigo 0 si todo va bien; 2 si la GPU no la admite.

#include <CramionDM/Input.h>
#include <CramionDM/Window.h>
#include <CramionFX/asset/ClusterHierarchy.h>
#include <CramionFX/asset/ImageFile.h>
#include <CramionFX/asset/Model.h>
#include <CramionFX/scene/Scene.h>
#include <CramionFX/vk/VulkanRenderer.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

using namespace cramion;
using core::Vec2;
using core::Vec3;
using core::Vec4;

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kHour = 16.2f;  // el sol

struct Options {
    std::uint32_t width = 1600;
    std::uint32_t height = 900;
    float triangles = 4.0f;  // millones por roca
    int copies = 100;
    int frames = 120;
    int warmup = 60;
    float pixel_error = 0.0f;  // 0 = el del motor
    int rt = 0;
    std::string upscaler = "taa";
    bool full = true;
    bool validation = true;
    bool flight = false;
    bool holes = false;
    bool shadows = false;
    bool churn = false;
    bool curve = false;
    std::filesystem::path out;
    bool has_camera = false;
    float camera[6] = {};
};

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        const auto number = [&] { return static_cast<float>(std::atof(next().c_str())); };
        if (a == "--width") o.width = static_cast<std::uint32_t>(std::max(64.0f, number()));
        else if (a == "--height") o.height = static_cast<std::uint32_t>(std::max(64.0f, number()));
        else if (a == "--triangles") o.triangles = std::clamp(number(), 0.05f, 16.0f);
        else if (a == "--copies") o.copies = std::clamp(static_cast<int>(number()), 1, 10000);
        else if (a == "--frames") o.frames = std::max(4, static_cast<int>(number()));
        else if (a == "--warmup") o.warmup = std::max(0, static_cast<int>(number()));
        else if (a == "--pixel-error") o.pixel_error = number();
        else if (a == "--rt") o.rt = static_cast<int>(number());
        else if (a == "--upscaler") o.upscaler = next();
        else if (a == "--no-full") o.full = false;
        else if (a == "--no-validation") o.validation = false;
        else if (a == "--flight") o.flight = true;
        else if (a == "--holes") o.holes = true;
        else if (a == "--shadows") o.shadows = true;
        else if (a == "--churn") o.churn = true;
        else if (a == "--curve") o.curve = true;
        else if (a == "--out") o.out = next();
        else if (a == "--camera") {
            o.has_camera = std::sscanf(next().c_str(), "%f,%f,%f,%f,%f,%f", &o.camera[0], &o.camera[1], &o.camera[2],
                                       &o.camera[3], &o.camera[4], &o.camera[5]) == 6;
        } else {
            // (Seguir como si nada seria medir otra cosa de la pedida.)
            std::cerr << "Opcion desconocida: " << a << "\n";
            std::exit(1);
        }
    }
    return o;
}

// --- La roca ---

// Las filas [0, count) entre varios hilos.
template <typename Body>
void parallelRows(std::size_t count, Body&& body) {
    const std::size_t threads = std::clamp<std::size_t>(std::thread::hardware_concurrency() / 2, 1, 8);
    std::vector<std::thread> pool;
    for (std::size_t t = 1; t < threads; ++t) {
        pool.emplace_back([&, t] { body(count * t / threads, count * (t + 1) / threads); });
    }
    body(0, count / threads);
    for (std::thread& thread : pool) thread.join();
}

core::Mat4 rotateY(float radians) {
    core::Mat4 m = core::Mat4::identity();
    m.m[0][0] = m.m[2][2] = std::cos(radians);
    m.m[2][0] = std::sin(radians);
    m.m[0][2] = -m.m[2][0];
    return m;
}

std::uint32_t hash(int x, int y, int z) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 0x8DA6B343u ^ static_cast<std::uint32_t>(y) * 0xD8163841u ^
                      static_cast<std::uint32_t>(z) * 0xCB1AB31Fu;
    h ^= h >> 13u;
    h *= 0x5BD1E995u;
    return h ^ (h >> 15u);
}

// Ruido de gradiente, de -1 a 1.
float noise(const Vec3& p) {
    const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy), iz = static_cast<int>(fz);
    const float x = p.x - fx, y = p.y - fy, z = p.z - fz;
    const auto fade = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float u = fade(x), v = fade(y), w = fade(z);
    const auto corner = [&](int cx, int cy, int cz) {
        const std::uint32_t h = hash(ix + cx, iy + cy, iz + cz) & 15u;
        const float a = x - static_cast<float>(cx), b = y - static_cast<float>(cy), c = z - static_cast<float>(cz);
        const float s = h < 8u ? a : b;
        const float t = h < 4u ? b : (h == 12u || h == 14u) ? a : c;
        return ((h & 1u) != 0u ? -s : s) + ((h & 2u) != 0u ? -t : t);
    };
    const auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
    return mix(mix(mix(corner(0, 0, 0), corner(1, 0, 0), u), mix(corner(0, 1, 0), corner(1, 1, 0), u), v),
               mix(mix(corner(0, 0, 1), corner(1, 0, 1), u), mix(corner(0, 1, 1), corner(1, 1, 1), u), v), w);
}

float fbm(Vec3 p, int octaves) {
    float sum = 0.0f, weight = 0.5f;
    for (int i = 0; i < octaves; ++i) {
        sum += noise(p) * weight;
        p = p * 2.03f + Vec3{17.1f, 3.7f, 9.2f};
        weight *= 0.5f;
    }
    return sum;
}

// Aristas afiladas (1 en la cresta).
float ridged(Vec3 p, int octaves) {
    float sum = 0.0f, weight = 0.55f, carry = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        float n = 1.0f - std::abs(noise(p));
        n *= n;
        sum += n * weight * carry;
        carry = std::clamp(n * 1.6f, 0.0f, 1.0f);
        p = p * 2.11f + Vec3{5.3f, 11.9f, 1.4f};
        weight *= 0.5f;
    }
    return sum;
}

// Un pedrusco de unos 3 m: bloque, grietas, estratos y grano hasta el tamano de sus
// triangulos.
Vec3 rockPoint(const Vec3& dir) {
    const Vec3 body{dir.x * 1.25f, dir.y * 1.45f, dir.z * 1.05f};
    float d = 0.55f * fbm(body * 0.9f + Vec3{4.0f, 1.0f, 7.0f}, 3);
    d += 0.42f * (ridged(body * 1.15f, 5) - 0.5f);
    // Estratos: escalones casi horizontales, ondulados.
    const float layer = body.y * 5.5f + 1.7f * fbm(body * 1.3f, 3);
    const float step = layer - std::floor(layer);
    d += 0.055f * std::pow(step, 6.0f) - 0.035f * std::exp(-step * 14.0f);
    d += 0.045f * fbm(body * 9.0f, 4) + 0.012f * ridged(body * 28.0f, 3) + 0.0035f * fbm(body * 110.0f, 2);
    Vec3 p = body + dir * d;
    // Asentada en el suelo.
    constexpr float kFloor = -1.05f;
    if (p.y < kFloor) p.y = kFloor + (p.y - kFloor) * 0.12f;
    return p;
}

std::uint32_t rockColor(const Vec3& p) {
    const float layer = 0.5f + 0.5f * std::sin(p.y * 7.0f + 2.5f * fbm(p * 1.1f, 3));
    const float lichen = std::clamp((fbm(p * 2.4f + Vec3{31.0f, 0.0f, 5.0f}, 4) - 0.12f) * 6.0f, 0.0f, 1.0f);
    const float grain = 0.86f + 0.28f * fbm(p * 40.0f, 2);
    Vec3 color = Vec3{0.47f, 0.41f, 0.35f} * (1.0f - layer) + Vec3{0.66f, 0.58f, 0.49f} * layer;
    color = (color * (1.0f - lichen * 0.55f) + Vec3{0.36f, 0.42f, 0.24f} * (lichen * 0.55f)) * grain;
    const auto byte = [](float v) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return byte(color.x) | (byte(color.y) << 8u) | (byte(color.z) << 16u) | (255u << 24u);
}

asset::ModelData rock(float million_triangles, bool green) {
    // segmentos x anillos (la mitad) x 2 triangulos.
    const int segments = std::max(32, static_cast<int>(std::sqrt(static_cast<double>(million_triangles) * 1.0e6)));
    const int rings = segments / 2;
    const std::size_t stride = static_cast<std::size_t>(segments) + 1;
    std::vector<asset::SkinnedVertex> vertices(stride * static_cast<std::size_t>(rings + 1));
    std::vector<std::uint32_t> colors(vertices.size());
    const auto direction = [&](int r, int s) {
        const float theta = kPi * static_cast<float>(r) / static_cast<float>(rings);
        const float phi = 2.0f * kPi * static_cast<float>(((s % segments) + segments) % segments) / static_cast<float>(segments);
        if (r <= 0) return Vec3{0.0f, 1.0f, 0.0f};
        if (r >= rings) return Vec3{0.0f, -1.0f, 0.0f};
        return Vec3{std::sin(theta) * std::cos(phi), std::cos(theta), -std::sin(theta) * std::sin(phi)};
    };
    parallelRows(static_cast<std::size_t>(rings + 1), [&](std::size_t begin, std::size_t end) {
        for (std::size_t r = begin; r < end; ++r) {
            for (std::size_t s = 0; s < stride; ++s) {
                asset::SkinnedVertex& v = vertices[r * stride + s];
                v = asset::SkinnedVertex{};
                v.position = rockPoint(direction(static_cast<int>(r), static_cast<int>(s)));
                v.uv = Vec2{4.0f * static_cast<float>(s) / static_cast<float>(segments),
                            2.0f * static_cast<float>(r) / static_cast<float>(rings)};
                v.weights[0] = 1.0f;
                colors[r * stride + s] = green ? 0xFFFFFFFFu : rockColor(v.position);
            }
        }
    });
    // Normales: las de la rejilla (los vecinos de cada lado; la costura, dando la vuelta).
    parallelRows(static_cast<std::size_t>(rings + 1), [&](std::size_t begin, std::size_t end) {
        for (std::size_t row = begin; row < end; ++row) {
            const int r = static_cast<int>(row);
            for (int s = 0; s <= segments; ++s) {
                const auto at = [&](int rr, int ss) {
                    ss = ((ss % segments) + segments) % segments;
                    return vertices[static_cast<std::size_t>(rr) * stride + static_cast<std::size_t>(ss)].position;
                };
                asset::SkinnedVertex& v = vertices[row * stride + static_cast<std::size_t>(s)];
                Vec3 normal{0.0f, r == 0 ? 1.0f : -1.0f, 0.0f};
                Vec3 along{1.0f, 0.0f, 0.0f};
                if (r > 0 && r < rings) {
                    along = at(r, s + 1) - at(r, s - 1);
                    const Vec3 down = at(r + 1, s) - at(r - 1, s);
                    const Vec3 n = core::cross(down, along);
                    const float length = core::length(n);
                    normal = length > 1e-12f ? n * (1.0f / length) : core::normalize(v.position);
                }
                v.normal = normal;
                along = along - normal * core::dot(along, normal);
                const float length = core::length(along);
                along = length > 1e-9f ? along * (1.0f / length) : Vec3{0.0f, 0.0f, 1.0f};
                v.tangent = Vec4{along.x, along.y, along.z, 1.0f};
            }
        }
    });
    std::vector<std::uint32_t> indices;
    indices.reserve(static_cast<std::size_t>(segments) * static_cast<std::size_t>(rings) * 6);
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const auto i0 = static_cast<std::uint32_t>(static_cast<std::size_t>(r) * stride + static_cast<std::size_t>(s));
            const auto i1 = static_cast<std::uint32_t>(i0 + stride);
            if (r + 1 < rings) indices.insert(indices.end(), {i0, i1, i1 + 1});
            if (r > 0) indices.insert(indices.end(), {i0, i1 + 1, i0 + 1});
        }
    }

    asset::ModelData model;
    model.name = "Roca";
    model.nodes.push_back(asset::Node{"Roca", -1, core::Mat4::identity()});
    model.bones.push_back(asset::Bone{"Roca", 0, core::Mat4::identity()});
    asset::MaterialData material{};
    material.name = "Roca";
    material.roughness = 0.82f;
    material.metallic = 0.0f;
    if (green) {
        material.base_color = Vec4{0.0f, 1.0f, 0.0f, 1.0f};
    } else {
        material.vertex_color_albedo = true;
    }
    model.materials.push_back(material);
    asset::SubMesh submesh{};
    submesh.index_count = static_cast<std::uint32_t>(indices.size());
    submesh.node = 0;
    model.submeshes.push_back(submesh);
    model.vertices = std::move(vertices);
    model.indices = std::move(indices);
    model.vertex_colors = std::move(colors);
    asset::computeSubmeshBounds(model);
    return model;
}

asset::ModelData ground() {
    asset::ModelData model;
    model.name = "Suelo";
    model.nodes.push_back(asset::Node{"Suelo", -1, core::Mat4::identity()});
    model.bones.push_back(asset::Bone{"Suelo", 0, core::Mat4::identity()});
    asset::MaterialData material{};
    material.name = "Suelo";
    material.base_color = Vec4{0.42f, 0.38f, 0.33f, 1.0f};
    material.roughness = 0.95f;
    model.materials.push_back(material);
    std::vector<asset::SkinnedVertex> vertices(4);
    for (int i = 0; i < 4; ++i) {
        vertices[static_cast<std::size_t>(i)].position =
            Vec3{(i == 0 || i == 3) ? -400.0f : 400.0f, 0.0f, i < 2 ? 400.0f : -400.0f};
        vertices[static_cast<std::size_t>(i)].normal = Vec3{0.0f, 1.0f, 0.0f};
        vertices[static_cast<std::size_t>(i)].tangent = Vec4{1.0f, 0.0f, 0.0f, 1.0f};
        vertices[static_cast<std::size_t>(i)].weights[0] = 1.0f;
    }
    model.vertices = std::move(vertices);
    model.indices = std::vector<std::uint32_t>{0, 1, 2, 0, 2, 3};
    asset::SubMesh submesh{};
    submesh.index_count = 6;
    model.submeshes.push_back(submesh);
    asset::computeSubmeshBounds(model);
    return model;
}

// --- Medidas ---

enum class Mode { Full, Lods, Virtual };
const char* modeName(Mode mode) {
    return mode == Mode::Full ? "completa" : mode == Mode::Lods ? "LODs" : "virtualizada";
}

struct Bench {
    dm::Window& window;
    gfx::VulkanRenderer& renderer;
    scene::Scene scene;
    dm::Input input;

    void frame() {
        window.pumpEvents();
        renderer.applyPendingResize();
        scene.update(input, 1.0f / 60.0f);
        renderer.drawFrame(scene);
    }
    void setMode(Mode mode) {
        gfx::PostProcessSettings post = renderer.postProcess();
        post.lods = mode != Mode::Full;
        renderer.setPostProcess(post);
        gfx::GraphicsSettings graphics = renderer.graphicsSettings();
        graphics.virtual_geometry = mode == Mode::Virtual;
        renderer.setGraphicsSettings(graphics);
    }
    void setError(float pixels) {
        gfx::GraphicsSettings graphics = renderer.graphicsSettings();
        graphics.virtual_pixel_error = pixels;
        renderer.setGraphicsSettings(graphics);
    }
    // Hasta que la jerarquia esta en la GPU. false si no llega.
    bool waitVirtual() {
        const auto start = std::chrono::steady_clock::now();
        do {
            frame();
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(180)) return false;
        } while (renderer.virtualGeometryStats().pending > 0);
        // Un par mas: las cuentas de la GPU llegan con retraso.
        for (int i = 0; i < 4; ++i) frame();
        return renderer.virtualGeometryStats().meshes > 0;
    }
    std::uint64_t usedMemory() const {
        std::uint64_t used = 0, budget = 0;
        renderer.device().videoMemory(used, budget);
        return used;
    }
};

// Lo que cuesta un frame (medias de una tanda).
struct Cost {
    double gpu_ms = 0.0;
    double wall_ms = 0.0;
    double geometry_ms = 0.0;
    double shadows_ms = 0.0;  // de las cascadas del sol
    double cpu_ms = 0.0;      // sin contar la espera a la GPU ni la presentacion
};

struct Result {
    Mode mode = Mode::Full;
    Cost still;   // nada se mueve (las sombras se reutilizan)
    Cost moving;  // la camara se desplaza y el sol gira: las cascadas se rehacen
    std::uint64_t triangles = 0;
    asset::ImageRgba8 image;
};

template <typename Step>
Cost cost(Bench& bench, int frames, Step&& step) {
    Cost result;
    double total = 0.0;
    int samples = 0;
    bench.renderer.takeFrameTimings();
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) {
        step(i);
        bench.frame();
        const auto& timings = bench.renderer.gpuProfiler().lastTimings();
        if (timings.empty()) continue;
        for (const gfx::GpuTiming& t : timings) {
            const std::string name = t.name;
            if (name.find("Geometr") != std::string::npos) result.geometry_ms += t.milliseconds;
            if (name.rfind("Sombras", 0) == 0) result.shadows_ms += t.milliseconds;
        }
        total += bench.renderer.gpuProfiler().lastTotalMilliseconds();
        ++samples;
    }
    const auto cpu = bench.renderer.takeFrameTimings();
    bench.renderer.waitIdle();
    result.wall_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
    result.cpu_ms = static_cast<double>(cpu.actors_ms + cpu.uniforms_ms + cpu.record_ms + cpu.submit_ms - cpu.present_ms) / frames;
    if (samples > 0) {
        result.gpu_ms = total / samples;
        result.geometry_ms /= samples;
        result.shadows_ms /= samples;
    }
    return result;
}

Result measure(Bench& bench, Mode mode, int warmup, int frames, const Vec3& eye, const Vec3& target) {
    Result result;
    result.mode = mode;
    // Al frame `i` de un paseo de lado a lado con el sol girando.
    const auto stroll = [&](int i) {
        const float t = static_cast<float>(i) * 0.02f;
        bench.scene.placeCamera(eye + Vec3{1.5f * std::sin(t), 0.25f * std::sin(t * 0.7f), -0.8f * std::sin(t * 0.5f)}, target);
        bench.scene.setTimeOfDayHours(kHour + 0.0006f * static_cast<float>(i));
    };
    for (int i = 0; i < 10; ++i) {
        stroll(0);
        bench.frame();
    }
    result.moving = cost(bench, frames, stroll);
    bench.scene.setTimeOfDayHours(kHour);
    bench.scene.placeCamera(eye, target);
    for (int i = 0; i < warmup; ++i) bench.frame();
    result.still = cost(bench, frames, [](int) {});
    const auto stats = bench.renderer.virtualGeometryStats();
    result.triangles = mode == Mode::Virtual ? stats.view.triangles : bench.renderer.lodTriangles();
    bench.renderer.readSceneImage(result.image);
    return result;
}

struct Difference {
    double mean = 0.0;     // de 255
    double psnr = 0.0;     // dB
    double percent = 0.0;  // de los pixeles con algun canal a mas de 16
};

Difference difference(const asset::ImageRgba8& a, const asset::ImageRgba8& b, asset::ImageRgba8* map = nullptr) {
    Difference d;
    if (a.pixels.size() != b.pixels.size() || a.pixels.empty()) return d;
    if (map != nullptr) *map = a;
    double sum = 0.0, squares = 0.0;
    std::size_t bad = 0;
    const std::size_t count = a.pixels.size() / 4;
    for (std::size_t i = 0; i < count; ++i) {
        int worst = 0;
        for (std::size_t c = 0; c < 3; ++c) {
            const int delta = std::abs(static_cast<int>(a.pixels[i * 4 + c]) - static_cast<int>(b.pixels[i * 4 + c]));
            sum += delta;
            squares += delta * delta;
            worst = std::max(worst, delta);
        }
        if (worst > 16) ++bad;
        if (map != nullptr) {
            for (std::size_t c = 0; c < 3; ++c) map->pixels[i * 4 + c] = static_cast<std::uint8_t>(std::min(worst * 6, 255));
            map->pixels[i * 4 + 3] = 255;
        }
    }
    d.mean = sum / static_cast<double>(count * 3);
    const double mse = squares / static_cast<double>(count * 3);
    d.psnr = mse > 0.0 ? 10.0 * std::log10(255.0 * 255.0 / mse) : 99.0;
    d.percent = 100.0 * static_cast<double>(bad) / static_cast<double>(count);
    return d;
}

void save(const Options& options, const std::string& name, const asset::ImageRgba8& image) {
    if (options.out.empty() || image.pixels.empty()) return;
    std::filesystem::create_directories(options.out);
    asset::saveImagePng(options.out / name, image);
}

// --- Las copias ---

std::uint32_t addRock(Bench& bench, const Options& options, bool green) {
    const auto seconds = [](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
    };
    auto start = std::chrono::steady_clock::now();
    asset::ModelData model = rock(options.triangles, green);
    const double made = seconds(start);
    start = std::chrono::steady_clock::now();
    asset::clusterSubmeshes(model);
    const std::size_t lods = asset::generateLods(model);
    std::printf("Roca: %.2f M triangulos, %.2f M vertices (%.1f s); los LODs de siempre: %zu niveles en %.1f s\n",
                static_cast<double>(model.indices.size() / 3) / 1.0e6, static_cast<double>(model.vertices.size()) / 1.0e6, made,
                lods, seconds(start));
    return bench.scene.addModel(std::move(model));
}

void scatter(Bench& bench, std::uint32_t model, int copies) {
    const int side = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(copies)))));
    for (int i = 0; i < copies; ++i) {
        const int column = i % side, row = i / side;
        const std::uint32_t h = hash(column, 7, row);
        const float random = static_cast<float>(h & 1023u) / 1023.0f;
        const float x = (static_cast<float>(column) - 0.5f * static_cast<float>(side - 1)) * 5.2f +
                        (static_cast<float>((h >> 10u) & 255u) / 255.0f - 0.5f) * 1.6f;
        const float z = -static_cast<float>(row) * 5.2f + (static_cast<float>((h >> 18u) & 255u) / 255.0f - 0.5f) * 1.6f;
        const float size = 0.7f + 0.7f * random;
        bench.scene.spawnStatic(model, core::translate(Vec3{x, 0.98f * size, z}) * rotateY(random * 40.0f) *
                                           core::scale(Vec3{size, size, size}));
    }
}

int runCompare(Bench& bench, const Options& options) {
    const std::uint32_t model = addRock(bench, options, false);
    scatter(bench, model, options.copies);
    const Vec3 eye = options.has_camera ? Vec3{options.camera[0], options.camera[1], options.camera[2]} : Vec3{2.6f, 2.9f, 7.6f};
    const Vec3 target =
        options.has_camera ? Vec3{options.camera[3], options.camera[4], options.camera[5]} : Vec3{-1.5f, 0.6f, -9.0f};
    bench.scene.placeCamera(eye, target);
    const std::uint64_t before = bench.usedMemory();
    bench.setMode(Mode::Lods);
    bench.renderer.uploadModels(bench.scene);
    for (int i = 0; i < 30; ++i) bench.frame();
    bench.renderer.waitIdle();
    const std::uint64_t classic = bench.usedMemory();

    std::vector<Result> results;
    if (options.full) {
        bench.setMode(Mode::Full);
        results.push_back(measure(bench, Mode::Full, options.warmup, std::min(options.frames, 60), eye, target));
    }
    bench.setMode(Mode::Lods);
    results.push_back(measure(bench, Mode::Lods, options.warmup, options.frames, eye, target));
    bench.setMode(Mode::Virtual);
    const auto start = std::chrono::steady_clock::now();
    if (!bench.waitVirtual()) {
        std::cerr << "La jerarquia no llego\n";
        return 1;
    }
    const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    results.push_back(measure(bench, Mode::Virtual, options.warmup, options.frames, eye, target));
    const auto stats = bench.renderer.virtualGeometryStats();
    const std::uint64_t virtual_memory = bench.usedMemory();

    std::printf("GPU: %s, %ux%u, error %.2f px, RT %s, escalador %s\n", bench.renderer.device().name().c_str(), options.width,
                options.height, static_cast<double>(bench.renderer.graphicsSettings().virtual_pixel_error),
                bench.renderer.rayTracingActive() ? "si" : "no", options.upscaler.c_str());
    std::printf("%d copias de %.2f M triangulos = %.0f M; en el campo de vision, %.0f M\n", options.copies,
                static_cast<double>(stats.mesh_triangles) / 1.0e6,
                static_cast<double>(stats.mesh_triangles) * options.copies / 1.0e6,
                static_cast<double>(stats.view.source_triangles) / 1.0e6);
    std::printf("%-13s | quieta: %5s %7s %9s %6s | en marcha: %5s %7s %9s %7s %6s | %11s  %s\n", "", "FPS", "GPU ms",
                "geometria", "CPU", "FPS", "GPU ms", "geometria", "sombras", "CPU", "triangulos", "frente a la completa");
    const Result* reference = options.full ? &results.front() : nullptr;
    for (const Result& r : results) {
        std::printf("%-13s |         %5.0f %7.2f %9.2f %6.2f |            %5.0f %7.2f %9.2f %7.2f %6.2f | %8.2f M%s",
                    modeName(r.mode), 1000.0 / r.still.wall_ms, r.still.gpu_ms, r.still.geometry_ms, r.still.cpu_ms,
                    1000.0 / r.moving.wall_ms, r.moving.gpu_ms, r.moving.geometry_ms, r.moving.shadows_ms, r.moving.cpu_ms,
                    static_cast<double>(r.triangles) / 1.0e6, r.mode == Mode::Virtual ? " " : "*");
        if (reference != nullptr && r.mode != Mode::Full) {
            asset::ImageRgba8 map;
            const Difference d = difference(reference->image, r.image, &map);
            std::printf("  media %.3f/255, PSNR %.1f dB, cambian %.2f %%", d.mean, d.psnr, d.percent);
            save(options, std::string("dif_") + modeName(r.mode) + ".png", map);
        }
        std::printf("\n");
        save(options, std::string(modeName(r.mode)) + ".png", r.image);
    }
    std::printf("(* antes del recorte: los de cada objeto con su nivel; la virtualizada, los que se dibujan)\n");
    std::printf("Virtualizada: %u objetos, %u nodos de %u, %u clusteres (%u tapados, %u en la segunda fase)\n",
                stats.view.instances, stats.view.nodes, stats.view.candidates, stats.view.clusters, stats.view.clusters_occluded,
                stats.view.late_clusters);
    std::printf("Memoria: la malla con sus LODs y meshlets %.0f MB; la jerarquia %.1f MB mas (%.0f MB los vertices e indices "
                "originales); en uso %.0f -> %.0f MB. Lista en %.1f s\n",
                static_cast<double>(classic - std::min(before, classic)) / 1.0e6, static_cast<double>(stats.mesh_bytes) / 1.0e6,
                static_cast<double>(stats.source_bytes) / 1.0e6, static_cast<double>(classic) / 1.0e6,
                static_cast<double>(virtual_memory) / 1.0e6, waited);

    // Las vistas de depuracion.
    if (!options.out.empty()) {
        bench.renderer.setEditorHelpersEnabled(true);
        for (const auto& [view, name] : {std::pair{gfx::SceneDrawMode::VirtualClusters, "vista_clusteres.png"},
                                         std::pair{gfx::SceneDrawMode::VirtualLevels, "vista_niveles.png"}}) {
            bench.renderer.setSceneDrawMode(view);
            for (int i = 0; i < 30; ++i) bench.frame();
            asset::ImageRgba8 image;
            bench.renderer.readSceneImage(image);
            save(options, name, image);
        }
        bench.renderer.setSceneDrawMode(gfx::SceneDrawMode::Lit);
        bench.renderer.setEditorHelpersEnabled(false);
    }
    return 0;
}

// --- La camara avanza: saltos de detalle ---

int runFlight(Bench& bench, const Options& options) {
    const std::uint32_t model = addRock(bench, options, false);
    scatter(bench, model, options.copies);
    const int frames = std::min(options.frames, 400);
    const auto place = [&](int i) {
        // 6 cm por frame (a 60 FPS, 3.6 m/s: a la carrera), de lado al pasar.
        const float t = static_cast<float>(i) * 0.06f;
        const Vec3 eye{2.6f - 0.18f * t, 2.4f, 12.0f - t};
        bench.scene.placeCamera(eye, eye + Vec3{-0.25f, -0.12f, -1.0f});
    };
    place(0);
    bench.setMode(Mode::Virtual);
    bench.renderer.uploadModels(bench.scene);
    if (!bench.waitVirtual()) return 1;

    std::vector<std::vector<asset::ImageRgba8>> shots;
    const std::array<Mode, 3> modes = {Mode::Full, Mode::Lods, Mode::Virtual};
    for (const Mode mode : modes) {
        bench.setMode(mode);
        if (mode == Mode::Virtual && !bench.waitVirtual()) return 1;
        place(0);
        for (int i = 0; i < 40; ++i) bench.frame();
        std::vector<asset::ImageRgba8>& list = shots.emplace_back(static_cast<std::size_t>(frames));
        for (int i = 0; i < frames; ++i) {
            place(i);
            bench.frame();
            if (!bench.renderer.readSceneImage(list[static_cast<std::size_t>(i)])) return 1;
        }
    }
    // En cada pixel, lo que cambio desde el frame anterior y que en la completa no
    // cambio. La media y el percentil 99.9 de cada frame: un salto de un objeto entero
    // es un pico.
    const std::vector<asset::ImageRgba8>& reference = shots[0];
    std::array<double, 3> peak{};
    std::array<double, 3> error{};
    for (std::size_t m = 1; m < modes.size(); ++m) {
        std::vector<double> means;
        std::vector<int> tails;
        double worst_tail = 0.0;
        int worst_frame = 0;
        for (std::size_t i = 1; i < reference.size(); ++i) {
            const auto& now = shots[m][i].pixels;
            const auto& before = shots[m][i - 1].pixels;
            const auto& real_now = reference[i].pixels;
            const auto& real_before = reference[i - 1].pixels;
            std::array<std::size_t, 512> histogram{};
            double sum = 0.0;
            double off = 0.0;
            const std::size_t count = now.size() / 4;
            for (std::size_t p = 0; p < count; ++p) {
                const auto luma = [&](const std::vector<std::uint8_t>& image) {
                    return (static_cast<int>(image[p * 4]) * 54 + static_cast<int>(image[p * 4 + 1]) * 183 +
                            static_cast<int>(image[p * 4 + 2]) * 19) / 256;
                };
                const int real = luma(real_now);
                const int shown = luma(now);
                const int jump = std::abs((shown - luma(before)) - (real - luma(real_before)));
                ++histogram[static_cast<std::size_t>(std::min(jump, 511))];
                sum += jump;
                off += std::abs(shown - real);
            }
            std::size_t above = 0;
            int tail = 511;
            while (tail > 0 && above + histogram[static_cast<std::size_t>(tail)] < count / 1000) {
                above += histogram[static_cast<std::size_t>(tail)];
                --tail;
            }
            means.push_back(sum / static_cast<double>(count));
            tails.push_back(tail);
            error[m] += off / static_cast<double>(count);
            if (tail > worst_tail) {
                worst_tail = tail;
                worst_frame = static_cast<int>(i);
            }
        }
        error[m] /= static_cast<double>(means.size());
        std::vector<double> sorted = means;
        std::sort(sorted.begin(), sorted.end());
        double mean = 0.0;
        for (const double v : means) mean += v;
        mean /= static_cast<double>(means.size());
        peak[m] = sorted.back();
        std::printf("%-13s diferencia con la completa %.3f/255; de un frame al siguiente: media %.3f, el peor frame %.3f "
                    "(%.1f veces la mediana), percentil 99.9 del peor %.0f (frame %d)\n",
                    modeName(modes[m]), error[m], mean, sorted.back(), sorted.back() / std::max(sorted[sorted.size() / 2], 1e-6),
                    worst_tail, worst_frame);
        const auto k = static_cast<std::size_t>(worst_frame);
        save(options, std::string("vuelo_") + modeName(modes[m]) + ".png", shots[m][k]);
        if (m == 1) save(options, "vuelo_completa.png", reference[k]);
    }
    const bool smooth = peak[2] <= std::max(peak[1], 0.5) * 1.05;
    std::printf("Saltos de detalle: %s\n", smooth ? "OK" : "FALLA");
    shots.clear();

    // La oclusion solo puede quitar lo que no se ve: con ella y sin ella, la misma imagen
    // pixel a pixel. Con la camara a saltos (aparecen cosas en cada frame) y sin luz (nada
    // depende del numero de frame). Se perdona algun pixel suelto: dos superficies a la
    // misma profundidad exacta, y gana la que se dibuja antes. Un cluster mal quitado son
    // decenas de pixeles juntos.
    bench.renderer.setEditorHelpersEnabled(true);
    bench.renderer.setSceneDrawMode(gfx::SceneDrawMode::Unlit);
    const auto jump = [&](int i) {
        const float t = static_cast<float>(i) * 0.35f;
        const float turn = 0.5f * std::sin(static_cast<float>(i) * 0.7f);
        const Vec3 eye{2.6f + 5.0f * std::sin(t * 0.9f), 1.6f + 1.2f * std::sin(t * 0.5f), 12.0f - t};
        bench.scene.placeCamera(eye, eye + Vec3{-0.25f + turn, -0.10f, -1.0f});
    };
    std::vector<asset::ImageRgba8> shown;
    std::size_t different = 0, worst = 0;
    std::uint64_t occluded = 0, late = 0, drawn = 0, all = 0;
    const int jumps = std::min(frames, 100);
    for (const bool occlusion : {true, false}) {
        bench.renderer.setOcclusionCullingEnabled(occlusion);
        jump(0);
        for (int i = 0; i < 6; ++i) bench.frame();
        for (int i = 0; i < jumps; ++i) {
            jump(i);
            bench.frame();
            asset::ImageRgba8 image;
            if (!bench.renderer.readSceneImage(image)) return 1;
            const auto view = bench.renderer.virtualGeometryStats().view;
            if (occlusion) {
                occluded += view.clusters_occluded;
                late += view.late_clusters;
                drawn += view.clusters;
                shown.push_back(std::move(image));
                continue;
            }
            all += view.clusters;
            const std::vector<std::uint8_t>& other = shown[static_cast<std::size_t>(i)].pixels;
            std::size_t here = 0;
            for (std::size_t p = 0; p < image.pixels.size(); p += 4) {
                if (image.pixels[p] != other[p] || image.pixels[p + 1] != other[p + 1] || image.pixels[p + 2] != other[p + 2]) ++here;
            }
            if (here > worst) {
                worst = here;
                save(options, "oclusion_con.png", shown[static_cast<std::size_t>(i)]);
                save(options, "oclusion_sin.png", image);
            }
            different += here;
        }
    }
    bench.renderer.setOcclusionCullingEnabled(true);
    bench.renderer.setSceneDrawMode(gfx::SceneDrawMode::Lit);
    bench.renderer.setEditorHelpersEnabled(false);
    const bool same = worst <= 6;
    std::printf("Oclusion, a saltos: %zu pixeles distintos en %d frames (como mucho %zu en uno); %.1f k clusteres por frame "
                "(%.1f k en la segunda fase) en vez de %.1f k; %.1f k tapados -> %s\n",
                different, jumps, worst, static_cast<double>(drawn) / jumps / 1000.0,
                static_cast<double>(late) / jumps / 1000.0, static_cast<double>(all) / jumps / 1000.0,
                static_cast<double>(occluded) / jumps / 1000.0, same ? "OK" : "FALLA");
    return !smooth ? 7 : same ? 0 : 6;
}

// --- Una roca verde desde todas partes: ningun hueco ---

int runHoles(Bench& bench, const Options& options) {
    const std::uint32_t model = addRock(bench, options, true);
    struct Placement {
        const char* name;
        core::Mat4 transform;
        Vec3 center;
        float size;
    };
    const std::array<Placement, 3> placements = {
        Placement{"normal", core::translate(Vec3{0.0f, 1.0f, 0.0f}), Vec3{0.0f, 1.0f, 0.0f}, 1.0f},
        Placement{"a mitad de alto y girada",
                  core::translate(Vec3{40.0f, 1.0f, 0.0f}) * rotateY(0.7f) * core::scale(Vec3{1.3f, 0.65f, 1.0f}),
                  Vec3{40.0f, 1.0f, 0.0f}, 1.0f},
        Placement{"en espejo", core::translate(Vec3{-40.0f, 1.0f, 0.0f}) * core::scale(Vec3{-1.0f, 1.0f, 1.0f}),
                  Vec3{-40.0f, 1.0f, 0.0f}, 1.0f}};
    for (const Placement& p : placements) bench.scene.spawnStatic(model, p.transform);
    bench.scene.placeCamera(Vec3{0.0f, 2.0f, 6.0f}, Vec3{0.0f, 1.0f, 0.0f});
    // Sin luz: ni el rebote del verde en el suelo ni los brillos cuentan.
    bench.renderer.setEditorHelpersEnabled(true);
    bench.renderer.setSceneDrawMode(gfx::SceneDrawMode::Unlit);
    bench.setMode(Mode::Virtual);
    bench.renderer.uploadModels(bench.scene);
    if (!bench.waitVirtual()) {
        std::cerr << "La jerarquia no llego\n";
        return 1;
    }

    // Verde: la roca. Lo demas es el suelo (pardo) o el fondo.
    std::uint32_t width = 0, height = 0;
    const auto mask_of = [&](const asset::ImageRgba8& image) {
        width = image.width;
        height = image.height;
        std::vector<std::uint8_t> mask(static_cast<std::size_t>(width) * height);
        for (std::size_t i = 0; i < mask.size(); ++i) {
            const int r = image.pixels[i * 4], g = image.pixels[i * 4 + 1], b = image.pixels[i * 4 + 2];
            mask[i] = g > 90 && g > std::max(r, b) * 2 ? 1 : 0;
        }
        return mask;
    };
    const auto erode = [&](const std::vector<std::uint8_t>& mask, int radius) {
        const int w = static_cast<int>(width), h = static_cast<int>(height);
        std::vector<std::uint8_t> rows(mask.size(), 0), out(mask.size(), 0);
        for (int y = 0; y < h; ++y) {
            int run = 0;
            for (int x = 0; x < w; ++x) {
                run = mask[static_cast<std::size_t>(y * w + x)] != 0 ? run + 1 : 0;
                if (run >= 2 * radius + 1) rows[static_cast<std::size_t>(y * w + x - radius)] = 1;
            }
        }
        for (int x = 0; x < w; ++x) {
            int run = 0;
            for (int y = 0; y < h; ++y) {
                run = rows[static_cast<std::size_t>(y * w + x)] != 0 ? run + 1 : 0;
                if (run >= 2 * radius + 1) out[static_cast<std::size_t>((y - radius) * w + x)] = 1;
            }
        }
        return out;
    };

    constexpr int kViews = 60;
    std::vector<Vec3> eyes;
    for (int i = 0; i < kViews; ++i) {
        // De 1.9 a 90 m, dando vueltas y subiendo y bajando.
        const float t = static_cast<float>(i) / static_cast<float>(kViews - 1);
        const float distance = 1.9f * std::pow(90.0f / 1.9f, t);
        const float around = static_cast<float>(i) * 2.399963f;
        const float up = 0.12f + 0.75f * static_cast<float>((i * 7) % 13) / 13.0f;
        eyes.push_back(Vec3{std::cos(around) * std::cos(up), std::sin(up), std::sin(around) * std::cos(up)} * distance);
    }
    std::size_t total_holes = 0;
    std::size_t total_inside = 0;
    int failures = 0;
    const std::array<float, 4> errors = {0.5f, 1.0f, 3.0f, 8.0f};
    std::vector<std::vector<std::uint8_t>> references;
    const auto shoot = [&](const Vec3& eye, const Vec3& center, asset::ImageRgba8& image) {
        bench.scene.placeCamera(center + eye, center);
        // La primera lleva la piramide de la vista anterior (otra camara): lo que tapaba
        // alli no puede quitar nada aqui. Se mira esa misma.
        bench.frame();
        return bench.renderer.readSceneImage(image);
    };
    for (const Placement& placement : placements) {
        // La referencia: la misma malla con todo su detalle.
        bench.setMode(Mode::Full);
        for (int i = 0; i < 20; ++i) bench.frame();
        references.clear();
        for (const Vec3& eye : eyes) {
            asset::ImageRgba8 image;
            if (!shoot(eye, placement.center, image)) return 1;
            references.push_back(mask_of(image));
            if (&placement == &placements.front() && references.size() % 12 == 1) {
                save(options, "completa_" + std::to_string(references.size() - 1) + ".png", image);
            }
        }
        bench.setMode(Mode::Virtual);
        if (!bench.waitVirtual()) return 1;
        for (const bool occlusion : {true, false}) {
            bench.renderer.setOcclusionCullingEnabled(occlusion);
            for (const float error : errors) {
                bench.setError(error);
                std::size_t holes = 0, inside_total = 0;
                std::size_t worst = 0;
                int worst_view = 0;
                std::uint64_t fewest = UINT64_MAX, most = 0;
                asset::ImageRgba8 worst_image;
                std::vector<std::uint8_t> worst_mask;
                for (int v = 0; v < kViews; ++v) {
                    asset::ImageRgba8 image;
                    if (!shoot(eyes[static_cast<std::size_t>(v)], placement.center, image)) return 1;
                    const std::vector<std::uint8_t> mask = mask_of(image);
                    if (&placement == &placements.front() && occlusion && error == 1.0f && v % 12 == 0) {
                        save(options, "virtual_" + std::to_string(v) + ".png", image);
                    }
                    const std::vector<std::uint8_t> inside =
                        erode(references[static_cast<std::size_t>(v)], 2 + static_cast<int>(std::ceil(error)));
                    std::size_t here = 0;
                    std::vector<std::uint8_t> marks(mask.size(), 0);
                    for (std::size_t p = 0; p < mask.size(); ++p) {
                        if (inside[p] == 0) continue;
                        ++inside_total;
                        if (mask[p] == 0) {
                            ++here;
                            marks[p] = 1;
                        }
                    }
                    holes += here;
                    if (here > worst) {
                        worst = here;
                        worst_view = v;
                        worst_image = image;
                        worst_mask = std::move(marks);
                    }
                    const std::uint64_t triangles = bench.renderer.virtualGeometryStats().view.triangles;
                    fewest = std::min(fewest, triangles);
                    most = std::max(most, triangles);
                }
                std::printf("  %-26s oclusion %s, error %.1f px: %zu huecos en %.2f M pixeles de dentro (de %llu a %llu "
                            "triangulos)%s\n",
                            placement.name, occlusion ? "si" : "no", static_cast<double>(error), holes,
                            static_cast<double>(inside_total) / 1.0e6, static_cast<unsigned long long>(most),
                            static_cast<unsigned long long>(fewest), holes == 0 ? "" : "  <-- FALLA");
                total_holes += holes;
                total_inside += inside_total;
                if (holes > 0) {
                    ++failures;
                    for (std::size_t p = 0; p < worst_mask.size(); ++p) {
                        if (worst_mask[p] == 0) continue;
                        worst_image.pixels[p * 4] = 255;
                        worst_image.pixels[p * 4 + 1] = worst_image.pixels[p * 4 + 2] = 0;
                    }
                    save(options, "huecos_" + std::to_string(failures) + "_vista" + std::to_string(worst_view) + ".png", worst_image);
                }
            }
        }
        bench.renderer.setOcclusionCullingEnabled(true);
    }
    std::printf("Huecos: %zu en %.1f M pixeles -> %s\n", total_holes, static_cast<double>(total_inside) / 1.0e6,
                total_holes == 0 && total_inside > 0 ? "OK" : "FALLA");
    return total_holes == 0 && total_inside > 0 ? 0 : 5;
}

// --- Triangulos segun el error ---

// Los triangulos de una malla en una rejilla, para saber a que distancia queda un
// punto de su superficie.
class Surface {
public:
    Surface(const std::vector<Vec3>& corners, float cell) : corners_(corners), cell_(cell) {
        low_ = high_ = corners[0];
        for (const Vec3& p : corners) {
            low_ = Vec3{std::min(low_.x, p.x), std::min(low_.y, p.y), std::min(low_.z, p.z)};
            high_ = Vec3{std::max(high_.x, p.x), std::max(high_.y, p.y), std::max(high_.z, p.z)};
        }
        nx_ = static_cast<int>((high_.x - low_.x) / cell_) + 1;
        ny_ = static_cast<int>((high_.y - low_.y) / cell_) + 1;
        nz_ = static_cast<int>((high_.z - low_.z) / cell_) + 1;
        starts_.assign(static_cast<std::size_t>(nx_) * ny_ * nz_ + 1, 0);
        const auto each = [&](auto&& visit) {
            for (std::uint32_t t = 0; t < corners.size() / 3; ++t) {
                const Vec3 &a = corners[t * 3], &b = corners[t * 3 + 1], &c = corners[t * 3 + 2];
                const int x0 = cx(std::min({a.x, b.x, c.x})), x1 = cx(std::max({a.x, b.x, c.x}));
                const int y0 = cy(std::min({a.y, b.y, c.y})), y1 = cy(std::max({a.y, b.y, c.y}));
                const int z0 = cz(std::min({a.z, b.z, c.z})), z1 = cz(std::max({a.z, b.z, c.z}));
                for (int z = z0; z <= z1; ++z)
                    for (int y = y0; y <= y1; ++y)
                        for (int x = x0; x <= x1; ++x) visit(index(x, y, z), t);
            }
        };
        each([&](std::size_t i, std::uint32_t) { ++starts_[i + 1]; });
        for (std::size_t i = 1; i < starts_.size(); ++i) starts_[i] += starts_[i - 1];
        items_.resize(starts_.back());
        std::vector<std::uint32_t> fill(starts_.begin(), starts_.end() - 1);
        each([&](std::size_t i, std::uint32_t t) { items_[fill[i]++] = t; });
    }

    float distance(const Vec3& p) const {
        const int x = cx(p.x), y = cy(p.y), z = cz(p.z);
        float best = 1e30f;
        for (int ring = 0; ring < 64; ++ring) {
            for (int k = std::max(z - ring, 0); k <= std::min(z + ring, nz_ - 1); ++k)
                for (int j = std::max(y - ring, 0); j <= std::min(y + ring, ny_ - 1); ++j)
                    for (int i = std::max(x - ring, 0); i <= std::min(x + ring, nx_ - 1); ++i) {
                        if (std::max({std::abs(i - x), std::abs(j - y), std::abs(k - z)}) != ring) continue;
                        const std::size_t c = index(i, j, k);
                        for (std::uint32_t n = starts_[c]; n < starts_[c + 1]; ++n) best = std::min(best, toTriangle(p, items_[n]));
                    }
            // Lo que falte esta a mas de `ring` celdas.
            const float reached = static_cast<float>(ring) * cell_;
            if (best <= reached * reached) break;
        }
        return std::sqrt(best);
    }

private:
    int cx(float v) const { return std::clamp(static_cast<int>((v - low_.x) / cell_), 0, nx_ - 1); }
    int cy(float v) const { return std::clamp(static_cast<int>((v - low_.y) / cell_), 0, ny_ - 1); }
    int cz(float v) const { return std::clamp(static_cast<int>((v - low_.z) / cell_), 0, nz_ - 1); }
    std::size_t index(int x, int y, int z) const {
        return (static_cast<std::size_t>(z) * static_cast<std::size_t>(ny_) + static_cast<std::size_t>(y)) *
                   static_cast<std::size_t>(nx_) + static_cast<std::size_t>(x);
    }
    // Distancia al cuadrado (Ericson, Real-Time Collision Detection, 5.1.5).
    float toTriangle(const Vec3& p, std::uint32_t t) const {
        const Vec3 &a = corners_[t * 3], &b = corners_[t * 3 + 1], &c = corners_[t * 3 + 2];
        const Vec3 ab = b - a, ac = c - a, ap = p - a;
        const auto to = [&](const Vec3& q) { return core::dot(p - q, p - q); };
        const float d1 = core::dot(ab, ap), d2 = core::dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) return to(a);
        const Vec3 bp = p - b;
        const float d3 = core::dot(ab, bp), d4 = core::dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) return to(b);
        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return to(a + ab * (d1 / (d1 - d3)));
        const Vec3 cp = p - c;
        const float d5 = core::dot(ab, cp), d6 = core::dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) return to(c);
        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return to(a + ac * (d2 / (d2 - d6)));
        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) return to(b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6))));
        const float sum = va + vb + vc;
        if (!(sum > 0.0f)) return to(a);
        return to(a + ab * (vb / sum) + ac * (vc / sum));
    }

    const std::vector<Vec3>& corners_;
    float cell_;
    Vec3 low_, high_;
    int nx_ = 1, ny_ = 1, nz_ = 1;
    std::vector<std::uint32_t> starts_, items_;
};

// Lo que se separan de verdad dos superficies, mirando puntos al azar de cada una: la
// mediana, el percentil 99 y el 99.99 (mm).
struct Deviation {
    float median = 0.0f, p99 = 0.0f, p9999 = 0.0f;
};
Deviation deviation(const std::vector<Vec3>& a, const Surface& surface_a, const std::vector<Vec3>& b) {
    const Surface surface_b(b, 0.03f);
    constexpr std::size_t kSamples = 200000;
    std::vector<float> found(kSamples * 2);
    parallelRows(found.size(), [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const bool first = i < kSamples;
            const std::vector<Vec3>& from = first ? b : a;
            const auto random = [&](int k) {
                return static_cast<float>(hash(static_cast<int>(i), k, 91) & 0xFFFFFFu) / 16777216.0f;
            };
            const std::size_t t = static_cast<std::size_t>(random(1) * static_cast<float>(from.size() / 3)) % (from.size() / 3);
            float u = random(2), v = random(3);
            if (u + v > 1.0f) {
                u = 1.0f - u;
                v = 1.0f - v;
            }
            const Vec3 p = from[t * 3] * (1.0f - u - v) + from[t * 3 + 1] * u + from[t * 3 + 2] * v;
            found[i] = (first ? surface_a : surface_b).distance(p) * 1000.0f;
        }
    });
    std::sort(found.begin(), found.end());
    const auto at = [&](double q) { return found[static_cast<std::size_t>(q * static_cast<double>(found.size() - 1))]; };
    return {at(0.5), at(0.99), at(0.9999)};
}

int runCurve(const Options& options) {
    asset::ModelData model = rock(options.triangles, false);
    asset::clusterSubmeshes(model);
    asset::generateLods(model);
    asset::ClusterHierarchy hierarchy;
    const asset::ClusterSource source = asset::virtualizableSource(model, {1});
    asset::ClusterBuildOptions build;
    build.threads = 4;
    const auto start = std::chrono::steady_clock::now();
    if (!asset::buildClusterHierarchy(source, build, hierarchy)) return 1;
    std::printf("Jerarquia: %zu clusteres, %zu nodos, %u niveles, %.1f MB en %.2f s\n", hierarchy.clusters.size(),
                hierarchy.nodes.size(), hierarchy.levels, static_cast<double>(hierarchy.bytes()) / 1.0e6,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    // La malla original, y lo que se separa de ella cada version.
    std::vector<Vec3> original(model.indices.size());
    for (std::size_t i = 0; i < original.size(); ++i) original[i] = model.vertices[model.indices[i]].position;
    const Surface surface(original, 0.02f);
    std::printf("%-13s %10s | %11s %9s %7s | desviacion real, mm: %8s %8s %8s\n", "", "error mm", "triangulos", "clusteres",
                "nodos", "mediana", "99 %", "99.99 %");
    const auto row = [&](const char* name, float error, const std::vector<Vec3>& corners, std::size_t clusters, std::size_t nodes) {
        const Deviation d = deviation(original, surface, corners);
        std::printf("%-13s %10.2f | %11zu %9zu %7zu | %29.3f %8.3f %8.3f\n", name, static_cast<double>(error) * 1000.0,
                    corners.size() / 3, clusters, nodes, static_cast<double>(d.median), static_cast<double>(d.p99),
                    static_cast<double>(d.p9999));
    };
    for (const asset::MeshLod& lod : model.lods) {
        std::vector<Vec3> corners;
        for (const asset::SubMesh& submesh : lod.submeshes) {
            for (std::uint32_t i = 0; i < submesh.index_count; ++i) {
                corners.push_back(model.vertices[model.lod_indices[submesh.first_index + i]].position);
            }
        }
        row("LOD", lod.error, corners, lod.submeshes.size(), 0);
    }
    // Lo que se ve (con el error de normales y texturas) y las sombras (solo la forma).
    for (const bool shape : {false, true}) {
        for (float error = 0.0005f; error < 0.3f; error *= 1.6f) {
            std::vector<Vec3> corners;
            std::size_t clusters = 0, nodes = 0;
            for (const asset::HierarchyNode& node : hierarchy.nodes) {
                if ((shape ? node.parentShape() : node.parent_error) <= error) continue;
                ++nodes;
                for (std::uint32_t c = 0; c < node.cluster_count; ++c) {
                    const asset::HierarchyCluster& cluster = hierarchy.clusters[node.first_cluster + c];
                    if ((shape ? cluster.shape() : cluster.error) > error) continue;
                    ++clusters;
                    for (std::uint32_t i = 0; i < cluster.triangleCount() * 3; ++i) {
                        const std::uint8_t local = hierarchy.triangles[cluster.triangle_offset * 4u + i];
                        corners.push_back(model.vertices[hierarchy.vertices[cluster.vertex_offset + local]].position);
                    }
                }
            }
            row(shape ? "sus sombras" : "virtualizada", error, corners, clusters, nodes);
        }
    }
    return 0;
}

// --- Cambios con la GPU en marcha ---

// Motas de luz y manchas en el suelo. Con las rocas invisibles, lo unico que cambia de una
// malla a otra es su sombra, que puede moverse medio texel en el borde y nada dentro. La
// referencia son los LODs: con ellos el suelo se aparta lo mismo al mirar el mapa. De
// control, tambien las que solo tienen los LODs.
int runShadows(Bench& bench, const Options& options) {
    const std::uint32_t model = addRock(bench, options, false);
    scatter(bench, model, options.copies);
    for (scene::Actor& actor : bench.scene.actors()) actor.shadows_only = actor.model == model;
    bench.setMode(Mode::Virtual);
    bench.renderer.uploadModels(bench.scene);
    if (!bench.waitVirtual()) {
        std::cerr << "La jerarquia no llego\n";
        return 1;
    }

    // Lo que cumple `test` con todos sus vecinos a 10 pixeles: lejos del borde, que de
    // cerca se mueve algo mas que un pixel (el texel del mapa es mayor).
    const auto inside = [](const std::vector<int>& light, int width, int height, auto&& test) {
        constexpr int kRadius = 10;
        std::vector<std::uint8_t> rows(light.size(), 0), out(light.size(), 0);
        for (int y = 0; y < height; ++y) {
            for (int x = 0, run = 0; x < width; ++x) {
                run = test(light[static_cast<std::size_t>(y * width + x)]) ? run + 1 : 0;
                if (run >= 2 * kRadius + 1) rows[static_cast<std::size_t>(y * width + x - kRadius)] = 1;
            }
        }
        for (int x = 0; x < width; ++x) {
            for (int y = 0, run = 0; y < height; ++y) {
                run = rows[static_cast<std::size_t>(y * width + x)] != 0 ? run + 1 : 0;
                if (run >= 2 * kRadius + 1) out[static_cast<std::size_t>((y - kRadius) * width + x)] = 1;
            }
        }
        return out;
    };

    constexpr int kViews = 12;
    constexpr int kStep = 24;  // 8 de 255 en cada canal: se empieza a ver en una sombra lisa
    const std::array<float, 5> hours = {8.8f, 11.5f, 14.6f, 16.2f, 17.3f};
    const float side = 5.2f * std::ceil(std::sqrt(static_cast<float>(options.copies)));
    // Todas las vistas con una malla: cambiar de una a otra suelta la jerarquia y hay que
    // esperar a que vuelva.
    const auto shoot = [&](Mode mode, auto&& use) {
        bench.setMode(mode);
        if (mode == Mode::Virtual && !bench.waitVirtual()) return false;
        for (std::size_t h = 0; h < hours.size(); ++h) {
            bench.scene.setTimeOfDayHours(hours[h]);
            for (int view = 0; view < kViews; ++view) {
                // Siempre hacia el suelo: el horizonte, con su pixel de borde, no entra.
                Vec3 eye{0.9f, 1.5f, 3.6f}, target{0.45f, 0.0f, 1.8f};
                if (view > 0) {
                    // Entre las rocas (no se ven: da igual estar dentro de una), a la altura de los ojos o mas arriba.
                    const float around = static_cast<float>(view) * 2.399963f, across = static_cast<float>(view) / kViews;
                    eye = Vec3{0.45f * side * std::cos(around) * across, 1.2f + 0.45f * static_cast<float>(view),
                               2.6f - 0.5f * side + 0.45f * side * std::sin(around) * across};
                    target = eye + Vec3{3.0f * std::cos(around * 1.7f), -0.55f * eye.y - 1.6f, 3.0f * std::sin(around * 1.7f)};
                }
                bench.scene.placeCamera(eye, target);
                // (Los mapas de sombra se rehacen por turnos.)
                for (int i = 0; i < 16; ++i) bench.frame();
                asset::ImageRgba8 image;
                if (!bench.renderer.readSceneImage(image)) return false;
                if (mode == Mode::Virtual && bench.renderer.virtualGeometryStats().meshes == 0) return false;
                use(h, view, std::move(image));
            }
        }
        return true;
    };
    const auto light_of = [](const asset::ImageRgba8& image) {  // suma de los tres canales
        std::vector<int> light(image.pixels.size() / 4);
        for (std::size_t i = 0; i < light.size(); ++i) {
            light[i] = image.pixels[i * 4] + image.pixels[i * 4 + 1] + image.pixels[i * 4 + 2];
        }
        return light;
    };
    std::vector<asset::ImageRgba8> references;
    if (!shoot(Mode::Lods, [&](std::size_t, int, asset::ImageRgba8 image) { references.push_back(std::move(image)); })) return 1;

    struct Spots {
        std::size_t light = 0, dark = 0;
    };
    std::array<std::array<Spots, 5>, 2> found{};  // [0] solo en los LODs, [1] solo en la virtualizada
    std::size_t in_shadow = 0, in_sun = 0, worst = 0;
    int bad_views = 0;
    const auto compare = [&](std::size_t h, int view, const asset::ImageRgba8& image) {
        const asset::ImageRgba8& other = references[h * kViews + static_cast<std::size_t>(view)];
        const int width = static_cast<int>(image.width), height = static_cast<int>(image.height);
        const std::array<std::vector<int>, 2> light = {light_of(other), light_of(image)};
        std::vector<int> sorted = light[0];
        const auto deep = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 200);
        std::nth_element(sorted.begin(), deep, sorted.end());
        const int low = *deep;  // la sombra
        std::size_t spots = 0;
        for (std::size_t m = 0; m < 2; ++m) {
            const std::vector<int>& mine = light[m];
            const std::vector<int>& reference = light[1 - m];
            const std::vector<std::uint8_t> shadow = inside(reference, width, height, [&](int v) { return v < low + kStep; });
            const std::vector<std::uint8_t> sun = inside(reference, width, height, [&](int v) { return v > low + 6 * kStep; });
            spots = 0;
            for (std::size_t i = 0; i < reference.size(); ++i) {
                const bool leak = shadow[i] != 0 && mine[i] > reference[i] + kStep;
                const bool stain = sun[i] != 0 && mine[i] < reference[i] - kStep;
                found[m][h].light += leak ? 1 : 0;
                found[m][h].dark += stain ? 1 : 0;
                spots += leak || stain ? 1 : 0;
                if (m == 1) {
                    in_shadow += shadow[i];
                    in_sun += sun[i];
                }
            }
        }
        if (spots > 0) ++bad_views;
        if (spots >= worst) {
            worst = spots;
            save(options, "sombra_LODs.png", other);
            save(options, "sombra_virtualizada.png", image);
        }
    };
    if (!shoot(Mode::Virtual, [&](std::size_t h, int view, asset::ImageRgba8 image) { compare(h, view, image); })) return 1;

    std::array<Spots, 2> total{};
    for (std::size_t h = 0; h < hours.size(); ++h) {
        for (std::size_t m = 0; m < 2; ++m) {
            std::printf("Sol de las %4.1f h, %d vistas, solo en %-13s %5zu px de luz en la sombra, %5zu px oscuros al sol\n",
                        static_cast<double>(hours[h]), kViews, modeName(m == 0 ? Mode::Lods : Mode::Virtual),
                        found[m][h].light, found[m][h].dark);
            total[m].light += found[m][h].light;
            total[m].dark += found[m][h].dark;
        }
    }
    const bool checked = in_shadow > 100000 && in_sun > 100000;
    const bool ok = checked && total[1].light + total[1].dark == 0;
    std::printf("Sombras: %.2f M pixeles en sombra y %.1f M al sol; solo en la virtualizada %zu + %zu (%d vistas), solo en los "
                "LODs %zu + %zu -> %s\n",
                static_cast<double>(in_shadow) / 1.0e6, static_cast<double>(in_sun) / 1.0e6, total[1].light, total[1].dark,
                bad_views, total[0].light, total[0].dark, ok ? "OK" : "FALLA");
    return ok ? 0 : checked ? 8 : 1;
}

int runChurn(Bench& bench, const Options& options) {
    const std::uint32_t model = addRock(bench, options, false);
    scatter(bench, model, options.copies);
    bench.scene.placeCamera(Vec3{2.6f, 2.9f, 7.6f}, Vec3{-1.5f, 0.6f, -9.0f});
    bench.setMode(Mode::Virtual);
    bench.renderer.uploadModels(bench.scene);
    // Apagar con la jerarquia a medio hacer, y volver.
    for (int i = 0; i < 5; ++i) bench.frame();
    bench.setMode(Mode::Lods);
    for (int i = 0; i < 5; ++i) bench.frame();
    bench.setMode(Mode::Virtual);
    if (!bench.waitVirtual()) return 1;
    for (int round = 0; round < 6; ++round) {
        bench.setMode(round % 2 == 0 ? Mode::Lods : Mode::Virtual);
        for (int i = 0; i < 6; ++i) bench.frame();
        bench.setError(round % 3 == 0 ? 0.25f : round % 3 == 1 ? 1.0f : 8.0f);
    }
    bench.setMode(Mode::Virtual);
    if (!bench.waitVirtual()) return 1;
    // Cambiar un material en vivo: con alfa pasa al camino de siempre y vuelve.
    std::uint64_t with = 0, without = 0;
    {
        const auto set_alpha = [&](float alpha) {
            (*bench.renderer.materials(model))[0].base_color.w = alpha;
            for (int i = 0; i < 6; ++i) bench.frame();
            return bench.renderer.virtualGeometryStats().view.triangles;
        };
        with = set_alpha(1.0f);
        without = set_alpha(0.8f);
        set_alpha(1.0f);
    }
    // El mismo modelo otra vez (la recarga de un archivo): misma malla, otros buffers.
    bench.renderer.uploadModel(bench.scene, model);
    for (int i = 0; i < 6; ++i) bench.frame();
    if (!bench.waitVirtual()) return 1;
    // Otra malla en su sitio, con menos triangulos.
    {
        asset::ModelData other = rock(std::max(options.triangles * 0.25f, 0.05f), false);
        asset::clusterSubmeshes(other);
        asset::generateLods(other);
        bench.scene.replaceModel(model, std::move(other));
        for (int i = 0; i < 3; ++i) bench.frame();  // la escena ya la tiene y la GPU no
        bench.renderer.uploadModel(bench.scene, model);
        if (!bench.waitVirtual()) return 1;
    }
    const std::uint64_t replaced = bench.renderer.virtualGeometryStats().mesh_triangles;
    // Otra resolucion interna (piramide Hi-Z nueva), Render Texture desde otra camara.
    {
        gfx::GraphicsSettings graphics = bench.renderer.graphicsSettings();
        graphics.upscaler = gfx::Upscaler::Taa;
        graphics.quality = gfx::UpscaleQuality::Performance;
        bench.renderer.setGraphicsSettings(graphics);
        for (int i = 0; i < 8; ++i) bench.frame();
        graphics.quality = gfx::UpscaleQuality::Native;
        bench.renderer.setGraphicsSettings(graphics);
        for (int i = 0; i < 8; ++i) bench.frame();
        scene::Camera view = bench.scene.camera();
        view.setPosition(Vec3{-9.0f, 5.0f, 4.0f});
        view.lookAt(Vec3{0.0f, 0.5f, -8.0f});
        const std::int32_t id = bench.renderer.createRenderTexture(640, 360);
        asset::ImageRgba8 shot;
        if (id >= 0 && bench.renderer.renderToTexture(bench.scene, view, id) && bench.renderer.readRenderTexture(id, shot)) {
            save(options, "render_texture.png", shot);
        }
        for (int i = 0; i < 4; ++i) bench.frame();
        if (id >= 0) bench.renderer.destroyRenderTexture(id);
    }
    // El origen del mundo se mueve (mundos grandes).
    bench.renderer.shiftOrigin(Vec3{0.0f, 0.0f, 0.0f});
    for (int i = 0; i < 4; ++i) bench.frame();
    // Todo otra vez desde cero (abrir otra escena).
    bench.renderer.uploadModels(bench.scene);
    if (!bench.waitVirtual()) return 1;
    asset::ImageRgba8 image;
    bench.renderer.readSceneImage(image);
    save(options, "cambios.png", image);
    const bool ok = with > 0 && without == 0 && replaced < static_cast<std::uint64_t>(options.triangles * 1.0e6 * 0.5);
    std::printf("Cambios: material opaco %llu triangulos, con alfa %llu; malla cambiada %.2f M -> %s\n",
                static_cast<unsigned long long>(with), static_cast<unsigned long long>(without),
                static_cast<double>(replaced) / 1.0e6, ok ? "OK" : "FALLA");
    return ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    const Options options = parse(argc, argv);
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (options.curve) return runCurve(options);
    try {
        dm::Window window;
        if (!window.create({.title = L"Cramion virtual geometry bench", .width = options.width, .height = options.height,
                            .resizable = false, .visible = false})) {
            std::cerr << "No se pudo crear la ventana\n";
            return 1;
        }
        gfx::EngineInfo info;
        info.app_name = "cramion_virtual_bench";
        info.enable_validation = options.validation;
#if defined(__linux__) && !defined(__ANDROID__)
        const gfx::XlibWindow xlib{window.handle()->display, window.handle()->window};
        const gfx::NativeWindow native = &xlib;
#else
        const gfx::NativeWindow native = window.handle();
#endif
        gfx::VulkanRenderer renderer;
        renderer.initialize(info, native, window.width(), window.height());
        renderer.setEditorHelpersEnabled(false);
        int code = 2;
        if (!renderer.virtualGeometrySupported()) {
            std::cerr << "Esta GPU no admite la geometria virtualizada (mesh shaders)\n";
        } else {
            gfx::GraphicsSettings graphics = renderer.graphicsSettings();
            graphics.vsync = false;
            graphics.adaptive = false;
            graphics.upscaler = options.upscaler == "taa" && !options.flight && !options.holes ? gfx::Upscaler::Taa
                                                                                               : gfx::Upscaler::Off;
            graphics.quality = gfx::UpscaleQuality::Native;
            if (options.pixel_error > 0.0f) graphics.virtual_pixel_error = options.pixel_error;
            renderer.setGraphicsSettings(graphics);
            renderer.setRayTracingEnabled(options.rt != 0 && renderer.rayTracingSupported());
            renderer.setCloudsEnabled(false);
            // La misma exposicion en todas las imagenes.
            gfx::PostProcessSettings post = renderer.postProcess();
            post.auto_exposure = false;
            post.manual_exposure = 1.0f;
            post.volumetric_light = false;
            post.film_grain = 0.0f;
            renderer.setPostProcess(post);

            Bench bench{window, renderer, {}, {}};
            bench.scene.initialize();
            bench.scene.setDayCycleEnabled(false);
            bench.scene.setTimeOfDayHours(kHour);
            bench.scene.spawnStatic(bench.scene.addModel(ground()));
            bench.scene.camera().setAspectRatio(static_cast<float>(options.width) / static_cast<float>(options.height));
            code = options.holes    ? runHoles(bench, options)
                   : options.shadows ? runShadows(bench, options)
                   : options.flight ? runFlight(bench, options)
                   : options.churn  ? runChurn(bench, options)
                                    : runCompare(bench, options);
        }
        renderer.waitIdle();
        renderer.shutdown();
        window.destroy();
        if (code == 0) std::cout << "OK\n";
        return code;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << "\n";
        return 1;
    }
}
