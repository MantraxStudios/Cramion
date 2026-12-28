// Plantilla "auto": un coche de concepto para verlo de cerca y para conducirlo.
//
//   Main        un estudio de fotografia: cajas de luz de verdad, suelo que
//               refleja, plataforma que gira; se eligen pintura, llantas y acabado
//   Carretera   una isla con una carretera de costa: sol y cielo fisicos, mar,
//               monte y el coche con motor, cambio, suspension y neumaticos
//
// Los modelos, las texturas, el relieve y los sonidos salen de los programas de
// CramionEditor/tools/auto (ver FUENTES.txt junto a ellos).
#include "SystemUtil.h"
#include "TemplateCar.h"

#include <CramionCore/lighting/ReflectionProbes.h>
#include <CramionCore/asset/AssetManager.h>
#include <CramionCore/asset/Importer.h>
#include <CramionCore/asset/MaterialAsset.h>
#include <CramionCore/ecs/ModelInstantiation.h>
#include <CramionCore/spline/Spline.h>
#include <CramionCore/terrain/GroundLibrary.h>

#include <array>
#include <fstream>
#include <functional>
#include <map>
#include <stdexcept>

namespace cramion::editor::templates {
namespace {

constexpr const char* kId = "auto";

using assets::AssetRef;
using assets::MaterialAsset;
using assets::ShadingModel;

float linear(float srgb) { return std::pow(srgb, 2.2f); }

// Un modelo del paquete, importado en Assets/Modelos y leido (nodos, piezas y
// los nombres de sus materiales).
std::shared_ptr<assets::ModelAsset> importPart(Builder& b, const std::string& file) {
    const std::filesystem::path source = resource(kId, std::filesystem::path("Modelos") / file);
    if (source.empty()) throw std::runtime_error("falta plantillas/auto/Modelos/" + file);
    assets::ModelImportSettings settings;
    settings.combine_meshes = false;  // cada pieza (puertas, luces, volante) se mueve o se enciende sola
    const assets::ImportResult result = assets::importModel(source, b.project.assetsFolder() / "Modelos", settings);
    if (!result.ok) throw std::runtime_error(file + ": " + result.message);
    std::shared_ptr<assets::ModelAsset> model =
        assets::AssetManager::readModel(result.info.uuid, result.info.path, source.stem().string(), false);
    if (!model) throw std::runtime_error("no se pudo leer " + file);
    return model;
}

struct Materials {
    Builder& b;
    std::map<std::string, AssetRef> refs;

    AssetRef add(const std::string& name, const std::function<void(MaterialAsset&)>& set) {
        MaterialAsset m;
        set(m);
        const std::filesystem::path path = b.project.assetsFolder() / "Materiales" / (name + ".crmat");
        std::filesystem::create_directories(path.parent_path());
        std::string error;
        if (!assets::saveMaterial(m, path, &error)) throw std::runtime_error("material " + name + ": " + error);
        return refs[name] = AssetRef{m.uuid, assets::AssetType::Material};
    }
    // Color sRGB, rugosidad y metal.
    AssetRef plain(const std::string& name, const Vec3& srgb, float roughness, float metallic = 0.0f,
                   const std::function<void(MaterialAsset&)>& more = {}) {
        return add(name, [&](MaterialAsset& m) {
            m.base_color = core::Vec4{linear(srgb.x), linear(srgb.y), linear(srgb.z), 1.0f};
            m.roughness = roughness;
            m.metallic = metallic;
            if (more) more(m);
        });
    }
};

// --- Pinturas -------------------------------------------------------------------------
// Cada color es un .crmat y no un tinte: los rayos de los reflejos leen el
// material, y con un tinte el suelo seguiria reflejando el color de antes. El
// color base es la media de lo que pinta el shader: es lo que ven los rebotes.
struct Paint {
    const char* file;
    const char* name;
    Vec3 pigment;       // de frente (sRGB)
    Vec3 edge;          // de lado
    float metallic;     // cuanta lamina de aluminio lleva la base
    float flakes;
    float grain;        // mm
    float pearl;
    Vec3 pearl_tone;
};

constexpr std::array<Paint, 8> kPaints{{
    {"PinturaVerde", "Verde inglés", {0.036f, 0.160f, 0.130f}, {0.009f, 0.042f, 0.038f}, 0.66f, 0.30f, 0.32f, 0.05f, {0.5f, 0.85f, 0.8f}},
    {"PinturaGrafito", "Grafito", {0.205f, 0.210f, 0.222f}, {0.055f, 0.057f, 0.063f}, 0.85f, 0.38f, 0.38f, 0.0f, {1.0f, 1.0f, 1.0f}},
    {"PinturaTitanio", "Gris titanio", {0.42f, 0.42f, 0.43f}, {0.13f, 0.13f, 0.14f}, 0.95f, 0.45f, 0.40f, 0.0f, {1.0f, 1.0f, 1.0f}},
    {"PinturaBlanco", "Blanco perla", {0.86f, 0.86f, 0.84f}, {0.70f, 0.71f, 0.73f}, 0.18f, 0.14f, 0.35f, 0.35f, {0.75f, 0.85f, 1.0f}},
    {"PinturaNegro", "Negro ónice", {0.055f, 0.057f, 0.062f}, {0.02f, 0.02f, 0.025f}, 0.45f, 0.35f, 0.35f, 0.0f, {1.0f, 1.0f, 1.0f}},
    {"PinturaAzul", "Azul cobalto", {0.030f, 0.13f, 0.50f}, {0.008f, 0.015f, 0.12f}, 0.80f, 0.42f, 0.40f, 0.25f, {0.2f, 0.5f, 1.0f}},
    {"PinturaNaranja", "Naranja volcán", {0.80f, 0.20f, 0.018f}, {0.36f, 0.035f, 0.0f}, 0.60f, 0.32f, 0.38f, 0.25f, {1.0f, 0.75f, 0.2f}},
    {"PinturaRojo", "Rojo lava", {0.54f, 0.060f, 0.062f}, {0.13f, 0.018f, 0.022f}, 0.65f, 0.35f, 0.38f, 0.0f, {1.0f, 0.3f, 0.2f}},
}};

void paintMaterials(Materials& m) {
    for (const Paint& p : kPaints) {
        const auto linear3 = [](const Vec3& c) { return Vec3{linear(c.x), linear(c.y), linear(c.z)}; };
        const Vec3 front = linear3(p.pigment), side = linear3(p.edge);
        m.add(p.file, [&](MaterialAsset& a) {
            const float k = 0.35f * p.metallic;
            a.base_color = core::Vec4{front.x + (side.x - front.x) * k, front.y + (side.y - front.y) * k,
                                      front.z + (side.z - front.z) * k, 1.0f};
            a.roughness = 0.045f;
            a.metallic = 0.0f;
            a.shader = "Shaders/PinturaCoche.crshader";
            const auto color = [&](const char* key, const Vec3& c) { a.shader_values[key] = core::Vec4{c.x, c.y, c.z, 1.0f}; };
            const auto value = [&](const char* key, float v) { a.shader_values[key] = core::Vec4{v, 0.0f, 0.0f, 0.0f}; };
            color("pigmento", p.pigment);
            color("canto", p.edge);
            color("tono_perla", p.pearl_tone);
            value("metalizado", p.metallic);
            value("escamas", p.flakes);
            value("grano", p.grain);
            value("perla", p.pearl);
        });
    }
    m.refs["Pintura"] = m.refs.at("PinturaVerde");  // la de salida
}

// --- Materiales del coche ------------------------------------------------------------------
// Las UV de la carroceria, el interior y las llantas van en metros: el tiling
// de cada textura es 1 / lo que mide la foto.
void carMaterials(Materials& m) {
    paintMaterials(m);
    const auto maps = [](MaterialAsset& a, const std::string& name, bool color, bool roughness, float size) {
        a.normal = "Texturas/" + name + "_Normal.jpg";
        if (color) a.albedo = "Texturas/" + name + "_Color.jpg";
        if (roughness) a.roughness_map = "Texturas/" + name + "_Rugosidad.jpg";
        a.tiling = Vec2{1.0f / size, 1.0f / size};
    };
    const auto carbon = [&](const char* name, float tow, float satin) {
        m.plain(name, Vec3{0.16f, 0.16f, 0.165f}, 0.05f + 0.27f * satin, 0.0f, [&](MaterialAsset& a) {
            a.shader = "Shaders/FibraCarbono.crshader";
            a.shader_values["haz"] = core::Vec4{tow, 0.0f, 0.0f, 0.0f};
            a.shader_values["satinado"] = core::Vec4{satin, 0.0f, 0.0f, 0.0f};
        });
    };
    carbon("Carbono", 2.4f, 0.0f);

    // Plasticos y gomas. Ningun negro de verdad baja del 2% (0.15 en sRGB): con
    // menos, las ruedas y los bajos son un agujero en la foto; con mas, la goma
    // al sol parece polvo. El grano del plastico es el del cuero, mas menudo.
    m.plain("NegroBrillo", Vec3{0.10f, 0.10f, 0.105f}, 0.05f);
    m.plain("NegroMate", Vec3{0.20f, 0.20f, 0.20f}, 0.55f);
    m.plain("NegroSatinado", Vec3{0.13f, 0.13f, 0.135f}, 0.26f);
    // La orla negra de los cristales, impresa por dentro: el brillo lo pone el vidrio.
    m.plain("Serigrafia", Vec3{0.07f, 0.07f, 0.07f}, 0.95f, 0.0f, [](MaterialAsset& a) { a.reflectance = 0.0f; });
    // El fondo de las juntas y de las tomas de aire: un hueco no devuelve luz.
    m.plain("Junta", Vec3{0.05f, 0.05f, 0.05f}, 1.0f, 0.0f, [](MaterialAsset& a) { a.reflectance = 0.0f; });
    m.plain("Bajos", Vec3{0.16f, 0.16f, 0.16f}, 0.88f, 0.0f, [&](MaterialAsset& a) { maps(a, "Cuero", false, false, 0.22f); });
    m.plain("PlasticoInterior", Vec3{0.165f, 0.165f, 0.17f}, 0.62f, 0.0f, [&](MaterialAsset& a) {
        maps(a, "Cuero", false, false, 0.13f);
        a.normal_strength = 0.45f;
    });
    m.plain("Goma", Vec3{0.170f, 0.168f, 0.165f}, 0.82f);
    m.plain("Banda", Vec3{0.150f, 0.149f, 0.147f}, 0.84f, 0.0f, [](MaterialAsset& a) { a.shader = "Shaders/Neumatico.crshader"; });
    m.plain("Flanco", Vec3{0.150f, 0.149f, 0.147f}, 0.74f, 0.0f, [](MaterialAsset& a) {
        a.shader = "Shaders/Neumatico.crshader";
        a.normal = "Texturas/Flanco_Normal.jpg";
        a.roughness_map = "Texturas/Flanco_Rugosidad.jpg";
    });

    // Vidrios.
    const auto glass = [&](const char* name, const Vec3& tint, const std::function<void(MaterialAsset&)>& more = {}) {
        m.plain(name, tint, 0.03f, 0.0f, [&](MaterialAsset& a) {
            a.mode = assets::MaterialMode::Transparent;
            if (more) more(a);
        });
    };
    glass("Vidrio", Vec3{0.62f, 0.68f, 0.66f});
    // El mismo visto desde el asiento: sin el espejo del salpicadero.
    m.plain("VidrioDentro", Vec3{0.10f, 0.11f, 0.11f}, 0.05f, 0.0f, [](MaterialAsset& a) {
        a.mode = assets::MaterialMode::Transparent;
        a.blend = assets::TransparentBlend::Alpha;
        a.base_color.w = 0.07f;
    });
    glass("VidrioFaro", Vec3{1.0f, 1.0f, 1.0f});
    glass("VidrioPiloto", Vec3{0.62f, 0.05f, 0.05f});
    glass("Lente", Vec3{1.0f, 1.0f, 1.0f});

    // Metales.
    m.plain("Cromo", Vec3{0.90f, 0.90f, 0.91f}, 0.05f, 1.0f);
    m.plain("CromoOscuro", Vec3{0.42f, 0.42f, 0.44f}, 0.12f, 1.0f);
    m.plain("Aluminio", Vec3{0.80f, 0.80f, 0.81f}, 0.34f, 1.0f);
    m.plain("Titanio", Vec3{0.66f, 0.62f, 0.58f}, 0.25f, 1.0f);
    m.plain("Espejo", Vec3{0.96f, 0.96f, 0.97f}, 0.02f, 1.0f);
    m.plain("Herraje", Vec3{0.72f, 0.72f, 0.73f}, 0.30f, 1.0f);
    m.plain("LlantaPintura", Vec3{0.12f, 0.12f, 0.125f}, 0.20f, 0.6f);
    m.plain("LlantaSatinada", Vec3{0.60f, 0.61f, 0.63f}, 0.31f, 0.9f);
    m.plain("LlantaMecanizada", Vec3{0.84f, 0.85f, 0.86f}, 0.20f, 1.0f);
    m.plain("Disco", Vec3{0.52f, 0.52f, 0.52f}, 0.50f, 0.75f, [](MaterialAsset& a) {
        a.albedo = "Texturas/Disco_Color.jpg";
        a.roughness_map = "Texturas/Disco_Rugosidad.jpg";
        a.tiling = Vec2{3.0f, 12.5f};  // UV: vueltas y radio en metros (8 cm de pista)
    });
    m.plain("Pinza", Vec3{0.62f, 0.02f, 0.02f}, 0.10f);
    m.plain("PinzaTexto", Vec3{0.92f, 0.92f, 0.93f}, 0.35f);

    // Luces: encendidas y apagadas (Luces.cpp las cambia).
    const auto led = [&](const char* name, const Vec3& color, float power) {
        m.plain(name, Vec3{0.75f, 0.75f, 0.75f}, 0.3f, 0.0f, [&](MaterialAsset& a) {
            a.emissive = color;
            a.emissive_intensity = power;
        });
    };
    led("LedBlanco", Vec3{0.90f, 0.95f, 1.0f}, 3.0f);
    led("LedCruce", Vec3{0.93f, 0.96f, 1.0f}, 8.0f);
    led("LedRojo", Vec3{1.0f, 0.02f, 0.01f}, 2.0f);
    led("LedFreno", Vec3{1.0f, 0.03f, 0.01f}, 6.0f);
    led("LedAmbar", Vec3{1.0f, 0.32f, 0.02f}, 5.0f);
    m.plain("Catadioptrico", Vec3{0.45f, 0.02f, 0.02f}, 0.16f);
    m.plain("Matricula", Vec3{0.80f, 0.80f, 0.78f}, 0.42f);
    m.plain("LedApagado", Vec3{0.62f, 0.63f, 0.64f}, 0.25f);
    m.plain("LedRojoApagado", Vec3{0.34f, 0.02f, 0.02f}, 0.18f);
    m.plain("LedAmbarApagado", Vec3{0.42f, 0.145f, 0.02f}, 0.14f);

    // Interior: cuero negro y cognac, microfibra, alfombra y el cuadro.
    const Vec3 black{0.155f, 0.151f, 0.147f};
    const Vec3 tan{0.40f, 0.285f, 0.205f};
    m.plain("Cuero", black, 0.62f, 0.0f, [&](MaterialAsset& a) { maps(a, "Cuero", false, true, 0.30f); });
    m.plain("CueroColor", tan, 0.60f, 0.0f, [&](MaterialAsset& a) { maps(a, "Cuero", false, true, 0.30f); });
    m.plain("Perforado", tan, 0.66f, 0.0f, [&](MaterialAsset& a) { maps(a, "CueroPerforado", true, true, 0.30f); });
    m.plain("Microfibra", Vec3{0.14f, 0.14f, 0.145f}, 0.92f, 0.0f, [&](MaterialAsset& a) {
        a.shading = ShadingModel::Cloth;
        a.sheen = 0.10f;
        maps(a, "Microfibra", true, false, 0.285f);
    });
    m.plain("Alfombra", Vec3{0.18f, 0.18f, 0.18f}, 0.97f, 0.0f, [&](MaterialAsset& a) { maps(a, "Alfombra", true, false, 0.60f); });
    m.plain("Hilo", Vec3{0.62f, 0.43f, 0.28f}, 0.75f);  // las costuras
    m.plain("Pantalla", Vec3{0.02f, 0.02f, 0.02f}, 0.08f, 0.0f, [](MaterialAsset& a) {
        a.emissive = Vec3{1.0f, 1.0f, 1.0f};
        a.emissive_intensity = 0.30f;
        a.emissive_map = "Texturas/Cuadro.png";
    });
}

ecs::Entity part(ecs::Entity root, const std::string& name) {
    for (std::size_t i = 0; i < root.childCount(); ++i) {
        const ecs::Entity e = root.child(i);
        if (e.name() == name) return e;
    }
    throw std::runtime_error("falta la pieza " + name);
}

// Cada hueco de cada pieza, con el .crmat que se llama como su material.
void dress(ecs::Entity root, const assets::ModelAsset& model, const Materials& m) {
    const std::function<void(ecs::Entity)> visit = [&](ecs::Entity e) {
        if (ecs::MeshRenderer* mr = e.tryGet<ecs::MeshRenderer>()) {
            const asset::ModelData& part = *model.parts.at(static_cast<std::size_t>(mr->part));
            mr->materials.clear();
            for (const asset::MaterialData& md : part.materials) {
                const auto it = m.refs.find(md.name);
                if (it == m.refs.end()) throw std::runtime_error("material sin definir: " + md.name);
                mr->materials.push_back(it->second);
            }
        }
        for (std::size_t i = 0; i < e.childCount(); ++i) visit(e.child(i));
    };
    visit(root);
}

// --- Estudio -------------------------------------------------------------------------------
void studioMaterials(Materials& m) {
    // Un estudio de foto de coches: fondo que cae a gris muy oscuro, suelo de
    // hormigon pulido y la luz, de superficies. La caja del techo deja la linea que
    // recorre capo, techo y hombro; el aro (Texturas/Aro*.png, pintado como se
    // pinta con luz) lleva las dos tiras de perfil, la banda del costado y el
    // contraluz, y gira con la camara: cada encuadre tiene su luz.
    for (const auto& [suffix, glow] : {std::pair<const char*, float>{"", 0.014f}, {"Claro", 0.085f}, {"Negro", 0.0f}}) {
        m.plain(std::string("Fondo") + suffix, Vec3{0.12f, 0.12f, 0.125f}, 0.9f, 0.0f, [&, glow = glow](MaterialAsset& a) {
            a.reflectance = 0.0f;  // pintura mate de verdad: ni un brillo en la pared
            if (glow <= 0.0f) return;
            a.emissive = Vec3{0.93f, 0.96f, 1.0f};
            a.emissive_intensity = glow;
            a.emissive_map = "Texturas/FondoLuz.png";
        });
    }
    const auto floor = [&](const char* name, float repeat) {
        m.plain(name, Vec3{0.27f, 0.27f, 0.28f}, 0.21f, 0.0f, [&](MaterialAsset& a) {
            a.albedo = "Texturas/Hormigon_Color.jpg";
            a.normal = "Texturas/Hormigon_Normal.jpg";
            a.normal_strength = 0.05f;
            a.roughness_map = "Texturas/Hormigon_Rugosidad.jpg";
            a.tiling = Vec2{repeat, repeat};
        });
    };
    floor("Plataforma", 1.0f / 3.0f);   // sus UV van en metros
    floor("Ciclorama", 19.6f / 3.0f);  // y estas, de 0 a 1 en 19.6 m
    m.plain("TechoNegro", Vec3{0.06f, 0.06f, 0.065f}, 0.9f);
    m.plain("TelaNegra", Vec3{0.05f, 0.05f, 0.05f}, 0.95f);
    m.plain("AluminioEstudio", Vec3{0.30f, 0.30f, 0.31f}, 0.38f, 1.0f);
    const auto lamp = [&](const char* name, const Vec3& color, float power, const char* light) {
        m.plain(name, Vec3{0.05f, 0.05f, 0.05f}, 0.9f, 0.0f, [&](MaterialAsset& a) {
            a.emissive = color;
            a.emissive_intensity = power;
            a.emissive_map = light;
        });
    };
    const Vec3 warm{1.0f, 0.985f, 0.96f}, cold{0.95f, 0.98f, 1.0f};
    lamp("LuzCenital", warm, 3.6f, "Texturas/CajaCenital.png");
    lamp("LuzCenitalBaja", warm, 0.9f, "Texturas/CajaCenital.png");
    lamp("LuzPerfil", warm, 0.25f, "Texturas/CajaCenital.png");  // dibuja el techo y los hombros en la silueta
    lamp("LuzAro", warm, 2.4f, "Texturas/AroEstudio.png");
    lamp("LuzAroContraluz", cold, 2.6f, "Texturas/AroContraluz.png");
    lamp("LuzAroSilueta", cold, 2.0f, "Texturas/AroSilueta.png");
}

// Revelado de fotografia: la curva de una camara y nada mas. Lo que el motor
// anade de serie para los juegos (contraste, saturacion y viveza) deja la
// pintura roja sin una gota de verde ni de azul, y ya no parece pintura.
void grade(gfx::PostProcessSettings& p) {
    p.tonemapper = gfx::Tonemapper::AgxPunchy;
    p.contrast = 1.02f;
    p.saturation = 0.98f;
    p.vibrance = 0.0f;
    p.vignette_intensity = 0.2f;
}

// --- El coche ------------------------------------------------------------------------------
// El delante es -Z. Las ruedas: delantera izquierda, delantera derecha y las traseras.
constexpr std::array<const char*, 4> kWheelNames{"DI", "DD", "TI", "TD"};
constexpr float kFrontRadius = 0.343f, kRearRadius = 0.356f;  // 245/35 R20 y 305/30 R21
constexpr float kSquash = 0.007f;   // lo que cede la goma con el peso encima
constexpr float kLowered = 0.013f;  // la carroceria, mas cerca del suelo que en el modelo
constexpr float kFrontHub = kFrontRadius - kSquash + kLowered, kRearHub = kRearRadius - kSquash + kLowered;
constexpr std::array<Vec3, 4> kHubs{{{-0.748f, kFrontHub, -1.24f}, {0.748f, kFrontHub, -1.24f}, {-0.772f, kRearHub, 1.22f}, {0.772f, kRearHub, 1.22f}}};
constexpr float kMaxSteer = 34.0f;
// Capas de render del estudio: la sonda no ve el coche, y el aro de luz no sale
// en la foto (lo ven la pintura, el vidrio y la luz rebotada, que van por rayos).
constexpr std::uint32_t kCarLayer = 2u, kHiddenLightLayer = 4u;

struct Car {
    ecs::Entity root;
    std::array<ecs::Entity, 4> wheels;  // giran: neumatico, llanta y disco
    std::array<ecs::Entity, 4> mounts;  // no giran: pinza y buje (siguen la direccion y la suspension)
    ecs::Entity look, lights;
};

// El coche y sus dos juegos de ruedas (las de detras, mas anchas y una pulgada mayores).
struct CarModels {
    std::shared_ptr<const assets::ModelAsset> body, front_wheel, rear_wheel;
};

Car placeCar(Builder& b, const Materials& m, const CarModels& models, bool studio) {
    Car car;
    Materials rolling = m;  // la goma de las ruedas se aplasta al pisar; la de los cristales, no
    rolling.refs["Goma"] = m.refs.at("Banda");
    car.root = ecs::instantiateModel(b.world, *models.body);
    car.root.setName("Coche");
    dress(car.root, *models.body, m);
    for (std::size_t i = 0; i < 4; ++i) {
        const bool right = i % 2 == 1;
        const assets::ModelAsset& wheel_model = i < 2 ? *models.front_wheel : *models.rear_wheel;
        const Vec3 turned{0.0f, right ? 180.0f : 0.0f, 0.0f};  // la cara buena, siempre hacia fuera
        car.wheels[i] = b.world.create(std::string("Rueda ") + kWheelNames[i], car.root);
        car.mounts[i] = b.world.create(std::string("Mangueta ") + kWheelNames[i], car.root);
        car.wheels[i].setLocalPosition(kHubs[i]);
        car.mounts[i].setLocalPosition(kHubs[i]);
        ecs::Entity spinning = ecs::instantiateModel(b.world, wheel_model, car.wheels[i]);
        dress(spinning, wheel_model, rolling);
        spinning.setLocalEulerDegrees(turned);
        ecs::Entity still = b.world.create("Fija", car.mounts[i]);
        still.setLocalEulerDegrees(turned);
        part(spinning, right ? "PinzaD" : "Pinza").setParent(still, false);
        part(spinning, "Buje").setParent(still, false);
        b.world.destroy(part(spinning, right ? "Pinza" : "PinzaD"));
        part(spinning, "LlantaA").setActive(false);
        part(spinning, "LlantaC").setActive(false);
    }
    // Los faros alumbran de verdad (apagados hasta que Luces.cpp los enciende).
    for (int i = 0; i < 2; ++i) {
        const float side = i == 0 ? -1.0f : 1.0f;
        ecs::Entity lamp = ecs::createLight(b.world, ecs::LightType::Spot);
        lamp.setName(i == 0 ? "Faro I" : "Faro D");
        lamp.setParent(car.root, false);
        lamp.setLocalPosition(Vec3{0.62f * side, 0.62f, -2.02f});
        lamp.setLocalEulerDegrees(Vec3{-3.2f, -2.0f * side, 0.0f});
        ecs::Light& l = lamp.get<ecs::Light>();
        l.color = Vec3{0.92f, 0.96f, 1.0f};
        l.intensity = 0.0f;
        l.range = 90.0f;
        l.inner_angle = 2.0f;  // el haz se apaga poco a poco hacia los bordes
        l.outer_angle = 27.0f;
        l.source_radius = 0.06f;
        lamp.setActive(false);
    }
    const auto helper = [&](const char* name, const char* script, std::vector<scripting::CppScriptValue> values = {}) {
        ecs::Entity e = b.world.create(name, car.root);
        e.setLocalPosition(Vec3{0.0f, 0.8f, 0.0f});
        Builder::attach(e, script, std::move(values));
        return e;
    };
    car.look = helper("Aspecto", "Aspecto.cpp", {{"en_estudio", studio ? "true" : "false"}, {"polvo_inicial", Builder::number(studio ? 0.0f : 0.14f)}});
    car.lights = helper("Luces", "Luces.cpp");
    ecs::Entity dials = helper("Instrumentos", "Instrumentos.cpp");
    dials.setLocalPosition(Vec3{});
    carCluster(b, dials);
    return car;
}

ecs::Entity sound(Builder& b, ecs::Entity parent, const std::string& name, const Vec3& position, float volume, bool loop) {
    ecs::Entity e = b.world.create(name, parent);
    e.setLocalPosition(position);
    audio::AudioSource& a = e.add<audio::AudioSource>();
    a.clip = "Sonidos/" + name + ".wav";
    a.volume = volume;
    a.loop = loop;
    a.play_on_awake = loop;
    a.min_distance = 7.0f;
    a.max_distance = 220.0f;
    a.doppler = 0.6f;
    a.occlusion = false;
    return e;
}

// Motor central y traccion trasera: 1480 kg, 760 Nm, siete marchas.
void drive(Builder& b, Car& car, ecs::Entity path) {
    physics::BoxCollider& body = car.root.add<physics::BoxCollider>();
    body.size = Vec3{1.78f, 0.42f, 4.15f};
    body.center = Vec3{0.0f, 0.45f, 0.02f};
    body.material.friction = 0.25f;
    physics::CapsuleCollider& cabin = car.root.add<physics::CapsuleCollider>();
    cabin.axis = physics::CapsuleAxis::Z;
    cabin.radius = 0.44f;
    cabin.height = 2.3f;
    cabin.center = Vec3{0.0f, 0.80f, 0.30f};
    cabin.material.friction = 0.25f;
    physics::Rigidbody& rb = car.root.add<physics::Rigidbody>();
    rb.mass = 1480.0f;
    rb.linear_damping = 0.01f;
    rb.angular_damping = 0.12f;
    rb.continuous = true;
    rb.allow_sleep = false;

    // Los sonidos del motor, detras de la cabina; Motor.cpp los mezcla.
    ecs::Entity engine = b.world.create("Motor", car.root);
    const Vec3 back{0.0f, 0.55f, 1.60f};
    for (const char* loop : {"MotorGas1000", "MotorGas2200", "MotorGas3800", "MotorGas5600", "MotorGas7800", "MotorRetencion2000",
                             "MotorRetencion4200", "MotorRetencion6800"}) {
        sound(b, engine, loop, back, 0.0f, true);
    }
    sound(b, engine, "Arranque", back, 0.75f, false);
    sound(b, engine, "Rodadura", Vec3{0.0f, 0.2f, 0.0f}, 0.0f, true);
    sound(b, engine, "Viento", Vec3{0.0f, 1.0f, -0.5f}, 0.0f, true);
    const ecs::Entity skid = sound(b, engine, "Derrape", Vec3{0.0f, 0.1f, 1.3f}, 0.0f, true);
    Builder::attach(engine, "Motor.cpp");

    physics::Vehicle& v = car.root.add<physics::Vehicle>();
    v.keyboard = false;  // lo conduce Conduccion.cpp
    v.engine_torque = 760.0f;
    v.min_rpm = 950.0f;
    v.max_rpm = 8600.0f;
    v.torque_curve = {{0.0f, 0.72f}, {0.18f, 0.92f}, {0.45f, 1.0f}, {0.75f, 1.0f}, {1.0f, 0.88f}};
    v.engine_inertia = 0.12f;
    // A 8200 rpm: 75, 120, 165, 210, 260, 305 y 345 km/h.
    v.gears = {{3.30f}, {2.10f}, {1.53f}, {1.19f}, {0.97f}, {0.83f}, {0.73f}};
    v.reverse_ratio = 3.0f;
    v.final_drive = 4.70f;
    v.automatic = false;  // la marcha la elige Conduccion.cpp
    v.clutch_strength = 25.0f;
    v.limited_slip = 1.25f;
    v.anti_roll_stiffness = 300.0f;  // unos 2 grados de balanceo a 1.3 g
    v.center_of_mass_offset = Vec3{0.0f, -0.10f, 0.09f};  // 42 / 58: el motor va detras
    v.steer_speed = 0.0f;  // el volante ya llega suavizado
    v.skid_sound = skid.uuid();
    v.skid_threshold = 0.30f;
    for (std::size_t i = 0; i < 4; ++i) {
        const bool front = i < 2;
        ecs::Entity wheel = b.world.create(car.wheels[i].name() + " (Wheel Collider)", car.root);
        physics::WheelCollider& w = wheel.add<physics::WheelCollider>();
        w.radius = (front ? kFrontRadius : kRearRadius) - kSquash;
        w.width = front ? 0.245f : 0.305f;
        w.mass = 21.0f;
        w.suspension_min = 0.02f;
        w.suspension_max = 0.15f;
        w.spring_frequency = front ? 2.3f : 2.5f;
        w.damping = 0.62f;
        w.max_steer_angle = front ? kMaxSteer : 0.0f;
        w.drive = !front;
        // Justo por debajo de bloquear: es lo que hace el ABS.
        w.max_brake_torque = front ? 2600.0f : 1300.0f;
        w.max_handbrake_torque = front ? 0.0f : 5200.0f;
        // La fisica saca la raiz de esto por la friccion del suelo (0.6): 1.3 g
        // delante y 1.45 detras, que lleva la goma mas ancha.
        w.grip = front ? 2.5f : 3.0f;
        w.forward_extremum_slip = 0.08f;
        w.forward_asymptote_slip = 0.5f;
        w.visual = car.wheels[i].uuid();
        // Lo que mide el muelle con el peso encima (medido con el coche parado):
        // asi el coche descansa a la altura con la que esta modelado.
        wheel.setLocalPosition(kHubs[i] + Vec3{0.0f, front ? 0.107f : 0.098f, 0.0f});
    }
    Builder::attach(car.root, "Conduccion.cpp", {{"trazado", entityValue(path)}, {"giro_maximo", Builder::number(kMaxSteer)}});
}

// --- Carretera -----------------------------------------------------------------------------
// Una isla de 2.6 km con una carretera de costa que le da la vuelta (5.9 km).
// El relieve (Terreno/Isla.crterrain) y las mallas de la carretera
// (Modelos/Carretera.glb) salen del mismo trazado: Terreno/Trazado.txt, un
// punto del eje cada 10 m.
constexpr float kIslandSize = 2600.0f;
constexpr float kIslandHeight = 420.0f;
constexpr float kIslandSea = 0.16f;                  // el mar (y = 0) a este 0..1 del relieve
constexpr Vec3 kViewpoint{-819.41f, 59.66f, 221.75f};  // el apartadero del mirador
constexpr float kViewpointYaw = 39.1f;
constexpr float kStartHour = 19.8f;  // el sol, bajo sobre el mar

std::vector<Vec3> roadPath() {
    std::vector<Vec3> points;
    std::ifstream in(resource(kId, "Terreno/Trazado.txt"));
    for (Vec3 p; in >> p.x >> p.y >> p.z;) points.push_back(p);
    if (points.size() < 10) throw std::runtime_error("falta plantillas/auto/Terreno/Trazado.txt");
    return points;
}

void roadMaterials(Materials& m) {
    const auto photo = [](MaterialAsset& a, const std::string& name, float size) {
        a.albedo = "Texturas/" + name + "_Color.jpg";
        a.normal = "Texturas/" + name + "_Normal.jpg";
        a.roughness_map = "Texturas/" + name + "_Rugosidad.jpg";
        a.tiling = Vec2{1.0f / size, 1.0f / size};
        a.base_color = core::Vec4{1.0f, 1.0f, 1.0f, 1.0f};
        a.roughness = 1.0f;
    };
    m.add("Asfalto", [&](MaterialAsset& a) {
        photo(a, "Asfalto", 2.0f);
        a.shader = "Shaders/Asfalto.crshader";
        a.shader_textures["asfalto"] = "Texturas/Asfalto_Color.jpg";
        a.shader_textures["grava"] = "Suelos/Grava_Color.jpg";
    });
    m.add("Hormigon", [&](MaterialAsset& a) { photo(a, "Hormigon", 3.0f); });
    m.add("Piedra", [&](MaterialAsset& a) { photo(a, "Piedra", 2.0f); });
    // El corte del monte ante el mirador: bloques de malla y piedras al pie.
    const auto rock = [](MaterialAsset& a, float size) {
        a.albedo = "Suelos/RocaClara_Color.jpg";
        a.normal = "Suelos/RocaClara_Normal.jpg";
        a.tiling = Vec2{1.0f / size, 1.0f / size};
        a.base_color = core::Vec4{0.92f, 0.90f, 0.86f, 1.0f};
        a.roughness = 0.94f;
    };
    m.add("RocaTalud", [&](MaterialAsset& a) {
        rock(a, 2.2f);
        a.shader = "Shaders/Roca.crshader";
        a.shader_textures["clara"] = "Suelos/RocaClara_Color.jpg";
        a.shader_textures["maciza"] = "Suelos/RocaMaciza_Color.jpg";
        a.shader_textures["relieve"] = "Suelos/RocaMaciza_Normal.jpg";
        a.shader_textures["tierra"] = "Suelos/TierraPiedras_Color.jpg";
    });
    m.add("RocaSuelta", [&](MaterialAsset& a) { rock(a, 0.9f); });
    m.plain("Galvanizado", Vec3{0.66f, 0.67f, 0.68f}, 0.46f, 0.85f);
    m.plain("Blanco", Vec3{0.86f, 0.86f, 0.84f}, 0.55f);
    m.plain("NegroSenal", Vec3{0.12f, 0.12f, 0.12f}, 0.5f);
    m.plain("Reflectante", Vec3{0.85f, 0.45f, 0.08f}, 0.25f);
    m.plain("PanelCurva", Vec3{1.0f, 1.0f, 1.0f}, 0.42f, 0.0f, [](MaterialAsset& a) { a.albedo = "Texturas/PanelCurva.png"; });
}

void placeIsland(Builder& b, const std::vector<Vec3>& path) {
    // El suelo: el juego mediterraneo de la biblioteca del motor.
    const terrain::GroundSet* set = terrain::findGroundSet("mediterraneo");
    const std::filesystem::path assets = b.project.assetsFolder();
    std::error_code error;
    std::filesystem::path library = sys::executableDir() / "suelos";
    if (!std::filesystem::exists(library / "FUENTES.txt", error)) {
        library = resource(kId, "Modelos").parent_path().parent_path().parent_path() / "suelos";  // en el codigo fuente
    }
    const bool photos = set != nullptr && std::filesystem::exists(library / "FUENTES.txt", error) &&
                        terrain::copyGroundTextures(*set, library.string(), (assets / "Suelos").string());
    copyResource(kId, "Terreno/Isla.crterrain", assets / "Terreno" / "Isla.crterrain");
    ecs::Entity island = b.world.create("Isla");
    island.setWorldPosition(Vec3{-kIslandSize * 0.5f, -kIslandSea * kIslandHeight, -kIslandSize * 0.5f});
    terrain::Terrain& t = island.add<terrain::Terrain>();
    t.data = "Terreno/Isla.crterrain";
    t.size = kIslandSize;
    t.height = kIslandHeight;
    t.resolution = 2049;
    t.splat_resolution = 2048;
    t.height_blend = true;
    if (set != nullptr) t.layers = terrain::groundLayers(*set, photos ? "Suelos" : "");
    // El monte cortado baja a 63 grados: ahi la tierra y la grava, puestas desde
    // arriba, se ven estiradas al doble. Por los tres ejes, no.
    for (const std::size_t i : {std::size_t{1}, std::size_t{2}, std::size_t{5}}) {
        if (i >= t.layers.size()) continue;
        t.layers[i].triplanar = true;
        t.layers[i].strata = 0.0f;
    }
    foliage::Grass& grass = island.add<foliage::Grass>();
    if (set != nullptr) {
        grass.base_color = set->grass_base;
        grass.tip_color = set->grass_tip;
        grass.dry_color = set->grass_dry;
    }
    grass.density = 320.0f;
    grass.height = 0.34f;
    grass.max_distance = 70.0f;
    grass.far_distance = 95.0f;  // las matas de lejos son triangulos y el teleobjetivo las descubre
    grass.moisture = 0.25f;
    grass.prepare(foliage::GrassPreset::Mediterranean);

    // Monte de pinos y encinas, sin arboles en la carretera ni delante del mirador.
    ecs::Entity forest = b.world.create("Monte");
    foliage::Foliage& f = forest.add<foliage::Foliage>();
    f.area = kIslandSize;
    f.density = 95.0f;
    f.seed = 12;
    f.species1 = 0;  // pino
    f.species2 = 6;  // encina
    f.species3 = 7;  // olivo
    f.pine = 0.62f;
    f.oak = 0.28f;
    f.birch = 0.10f;
    f.min_height = 6.0f;
    f.max_slope = 36.0f;
    f.tree_height = 0.82f;
    f.dryness = 0.25f;
    f.lod1_distance = 90.0f;
    f.lod2_distance = 380.0f;
    f.shadow_distance = 160.0f;
    for (const Vec3& p : path) f.clearings.push_back({p, 11.0f});
    f.clearings.push_back({Vec3{kViewpoint.x - 14.0f, kViewpoint.y, kViewpoint.z + 12.0f}, 34.0f});

    ecs::Entity sea = b.world.create("Mar");
    water::WaterBody& body = sea.add<water::WaterBody>();
    body = water::oceanPreset();
    body.wave_height = 0.7f;
    body.wavelength = 30.0f;
}

void placeRoad(Builder& b, const Materials& m, const assets::ModelAsset& model) {
    ecs::Entity road = ecs::instantiateModel(b.world, model);
    dress(road, model, m);
    for (std::size_t i = 0; i < road.childCount(); ++i) {
        ecs::Entity part = road.child(i);
        const std::string name = part.name();
        const bool wall = name.rfind("BarreraChoque", 0) == 0;
        if (wall || name.rfind("Calzada", 0) == 0 || name == "Pretil" || name == "Talud") {
            physics::MeshCollider& c = part.add<physics::MeshCollider>();
            c.material.friction = wall ? 0.15f : 1.0f;  // la barrera acompana al coche en vez de clavarlo
        }
        // La barrera de verdad (perfil en W y postes) no choca: choca un muro liso que no se ve.
        if (wall) part.get<ecs::MeshRenderer>().visible = false;
    }
}

// El sol a una hora (de 6:30 a 20:30): sale por el este, al sur a mediodia y se
// pone por el oeste, sobre el mar del mirador. Lo mismo hace Cielo.cpp.
Vec3 sunEuler(float hour) {
    const float t = std::clamp((hour - 6.5f) / 14.0f, 0.0f, 1.0f) * 3.14159265f;
    const float elevation = std::sin(t) * 62.0f;
    const float x = std::cos(t), z = std::sin(t) * 0.75f;  // hacia el sol, en planta
    return Vec3{-elevation, std::atan2(x, z) * 57.29578f, 0.0f};
}

void buildRoad(Builder& b, const Materials& m, const CarModels& car_models, const assets::ModelAsset& road_model, const assets::ModelAsset& cut_model) {
    b.world.setSceneUuid(Uuid::generate());
    ecs::Entity camera = ecs::createCamera(b.world);
    ecs::Camera& lens = camera.get<ecs::Camera>();
    lens.fov = 40.0f;
    lens.far_plane = 12000.0f;
    ecs::Entity sun = ecs::createLight(b.world, ecs::LightType::Directional);
    sun.setName("Sol");
    sun.setLocalEulerDegrees(sunEuler(kStartHour));
    ecs::Entity environment = b.world.create("Entorno");
    ecs::Sky& sky = environment.add<ecs::Sky>();
    sky.use_hdr = false;
    sky.clouds = true;
    sky.cloud_coverage = 0.38f;
    sky.cloud_type = 0.42f;
    ecs::PostProcessing& post = environment.add<ecs::PostProcessing>();
    gfx::PostProcessSettings& p = post.settings;
    grade(p);
    p.temperature = -10.0f;  // el balance de blancos de una camara: el ocaso, calido pero no naranja
    p.physical_sun = true;
    p.physical_sky = true;
    p.aerial_perspective = 1.0f;
    p.fog_density = 0.00025f;
    p.fog_height_falloff = 0.006f;
    p.volumetric_density = 0.0003f;
    p.lens_flare = 0.35f;
    const std::vector<Vec3> path = roadPath();
    placeIsland(b, path);
    placeRoad(b, m, road_model);
    placeRoad(b, m, cut_model);
    // El eje de la carretera como Spline: lo siguen el paseo automatico, las
    // camaras del borde y la R.
    ecs::Entity axis = b.world.create("Trazado");
    spline::Spline& curve = axis.add<spline::Spline>();
    curve.points.clear();
    for (const Vec3& point : path) curve.points.push_back(spline::SplinePoint{point});
    curve.closed = true;
    curve.resolution = 3.0f;
    curve.show_gizmo = false;

    Car car = placeCar(b, m, car_models, false);
    car.root.setLocalPosition(kViewpoint);
    car.root.setLocalEulerDegrees(Vec3{0.0f, kViewpointYaw, 0.0f});
    drive(b, car, axis);

    camera.setLocalPosition(kViewpoint + Vec3{4.0f, 1.8f, 5.2f});
    camera.setLocalEulerDegrees(Vec3{-7.0f, kViewpointYaw, 0.0f});
    camera.add<audio::AudioListener>();
    Builder::attach(camera, "Camara.cpp",
                    {{"coche", entityValue(car.root)}, {"trazado", entityValue(axis)}, {"salir_a", Builder::text("Main")}});
    ecs::Entity coast = sound(b, {}, "Costa", Vec3{}, 0.55f, true);
    coast.get<audio::AudioSource>().spatial = false;
    coast.get<audio::AudioSource>().bus = "Ambiente";
    Builder::attach(sun, "Cielo.cpp", {{"hora", Builder::number(kStartHour)}});

    CarUiTargets ui;
    ui.camera = camera;
    ui.look = car.look;
    ui.lights = car.lights;
    ui.sun = sun;
    carInterface(b, ui);
    b.save("Carretera");
}

void buildStudio(Builder& b, const Materials& m, const CarModels& car_models, const assets::ModelAsset& studio_model) {
    b.world.setSceneUuid(Uuid::generate());
    ecs::Entity camera = ecs::createCamera(b.world);
    camera.get<ecs::Camera>().fov = 16.1f;  // un 85 mm
    camera.setLocalPosition(Vec3{6.5f, 1.0f, -7.8f});
    ecs::Entity environment = b.world.create("Entorno");
    ecs::Sky& sky = environment.add<ecs::Sky>();
    sky.use_hdr = false;  // sin la foto de exteriores: el estudio es una caja cerrada
    sky.clouds = false;
    sky.color_mode = ecs::SkyColorMode::Gradient;
    sky.zenith_color = sky.horizon_color = sky.ground_color = Vec3{0.02f, 0.02f, 0.022f};
    ecs::PostProcessing& post = environment.add<ecs::PostProcessing>();
    grade(post.settings);
    post.settings.auto_exposure = false;
    post.settings.manual_exposure = 1.35f;
    post.settings.fog_density = 0.0f;
    post.settings.volumetric_light = false;
    post.settings.night_vision = 0.0f;
    // La luz la hacen las superficies: la caja y el aro son mallas que brillan, y
    // alumbran por los rayos, con su sombra blanda. Sin trazado de rayos no
    // alumbran a nadie: entonces Estudio.cpp enciende estos cuatro focos.
    camera.get<ecs::Camera>().culling_mask = ~kHiddenLightLayer;
    for (int i = 0; i < 4; ++i) {
        const float x = i % 2 == 0 ? -1.0f : 1.0f, z = i < 2 ? -1.0f : 1.0f;
        ecs::Entity spare = ecs::createLight(b.world, ecs::LightType::Spot);
        spare.setName("Sin rayos " + std::to_string(i + 1));
        const Vec3 from{3.4f * x, 4.2f, 3.6f * z}, to{0.4f * x, 0.45f, 0.9f * z};
        const Vec3 d{to.x - from.x, to.y - from.y, to.z - from.z};
        const float flat = std::sqrt(d.x * d.x + d.z * d.z);
        spare.setLocalPosition(from);
        // Mira a -Z: giro en Y hacia el objetivo y cabeceo hacia abajo.
        spare.setLocalEulerDegrees(Vec3{std::atan2(d.y, flat) * 57.29578f, std::atan2(-d.x, -d.z) * 57.29578f, 0.0f});
        ecs::Light& l = spare.get<ecs::Light>();
        l.color = Vec3{1.0f, 0.985f, 0.96f};
        l.intensity = 0.0f;
        l.range = 11.0f;
        l.inner_angle = 14.0f;
        l.outer_angle = 48.0f;
        l.source_radius = 0.6f;
    }
    ecs::Entity studio = ecs::instantiateModel(b.world, studio_model);
    studio.setName("Estudio");
    dress(studio, studio_model, m);
    for (const char* unseen : {"Aro", "AroFuera"}) part(studio, unseen).get<ecs::MeshRenderer>().render_layers = kHiddenLightLayer;

    // Lo que no va por rayos refleja esta sonda, horneada en marcha sin el coche
    // (Estudio.cpp). Su techo esta a la altura de la caja de luz.
    ecs::Entity probe = b.world.create("Sonda del estudio");
    probe.setLocalPosition(Vec3{0.0f, 1.5f, 0.0f});
    lighting::ReflectionProbeBox& box = probe.add<lighting::ReflectionProbeBox>();
    box.size = Vec3{13.0f, 3.0f, 13.0f};
    box.blend_distance = 0.1f;
    box.culling_mask = ~kCarLayer;

    // El coche, girado sobre la plataforma y con las ruedas vueltas: ensena la
    // llanta y no parece aparcado.
    constexpr float kTurn = 24.0f, kWheelTurn = -12.0f;
    Car car = placeCar(b, m, car_models, true);
    car.root.setLocalPosition(Vec3{0.0f, -kLowered, 0.0f});
    car.root.setLocalEulerDegrees(Vec3{0.0f, kTurn, 0.0f});
    const std::function<void(ecs::Entity)> layer = [&](ecs::Entity e) {
        if (ecs::MeshRenderer* mr = e.tryGet<ecs::MeshRenderer>()) mr->render_layers = kCarLayer;
        for (std::size_t i = 0; i < e.childCount(); ++i) layer(e.child(i));
    };
    layer(car.root);
    for (std::size_t i = 0; i < 2; ++i) {
        car.wheels[i].setLocalEulerDegrees(Vec3{0.0f, kWheelTurn, 0.0f});
        car.mounts[i].setLocalEulerDegrees(Vec3{0.0f, kWheelTurn, 0.0f});
    }
    camera.add<audio::AudioListener>();
    Builder::attach(camera, "Camara.cpp", {{"coche", entityValue(car.root)}, {"en_estudio", "true"}});
    Builder::attach(studio, "Estudio.cpp", {{"coche", entityValue(car.root)}, {"camara", entityValue(camera)}, {"angulo", Builder::number(kTurn)}});

    CarUiTargets ui;
    ui.studio = true;
    ui.camera = camera;
    ui.look = car.look;
    ui.lights = car.lights;
    ui.stage = studio;
    carInterface(b, ui);
    b.save("Main");
}

void build(project::ProjectInfo& project) {
    Builder studio(project);
    for (const char* folder : {"Shaders", "Texturas", "Sonidos", "Fuentes", "Interfaz"}) {
        copyResource(kId, folder, project.assetsFolder() / folder);
    }
    copyResource(kId, "CREDITOS.txt", project.assetsFolder() / "CREDITOS.txt");  // el coche es CC BY
    studio.scripts(kId);
    // A 330 km/h y con muelles duros, la fisica va al doble de pasos.
    physics::PhysicsSettings settings;
    settings.fixed_step = 1.0f / 120.0f;
    settings.max_substeps = 8;
    physics::savePhysicsSettings(project.settingsFolder() / "Physics.json", settings);
    // Con toda la luz del motor puesta: cada pixel la calcula un camino de rayos.
    // Donde la tarjeta no puede, el motor vuelve solo a la iluminacion hibrida.
    // Graficos.cpp sube la calidad en el estudio y en las fotos.
    std::ofstream(project.settingsFolder() / "Graphics.ini")
        << "version=2\nupscaler=" << static_cast<int>(gfx::Upscaler::Dlss) << "\nquality=" << static_cast<int>(gfx::UpscaleQuality::Quality)
        << "\nadaptive=0\nray_tracing=1\npath_tracing_realtime=1\npath_tracing_realtime_samples=2\npath_tracing_realtime_bounces=4"
           "\npath_tracing_sun_angle=0.53\nlighting_quality=1\ntexture_filtering=16\nshadow_resolution=4096\n";
    Materials m{studio, {}};
    carMaterials(m);
    studioMaterials(m);
    roadMaterials(m);
    const CarModels car_models{importPart(studio, "Coche.glb"), importPart(studio, "RuedaDelantera.glb"), importPart(studio, "RuedaTrasera.glb")};
    const auto studio_model = importPart(studio, "Estudio.glb");
    const auto road_model = importPart(studio, "Carretera.glb");
    const auto cut_model = importPart(studio, "Talud.glb");
    // La ultima que se guarda es la de inicio: el estudio.
    Builder road(project);
    buildRoad(road, m, car_models, *road_model, *cut_model);
    buildStudio(studio, m, car_models, *studio_model);
}

}  // namespace

BuiltInTemplate carTemplate() {
    return {ProjectTemplate{kId, "Coche hiperrealista", "Integradas",
                            "Un deportivo para verlo de cerca y para conducirlo.",
                            {"Estudio de fotografía y carretera de costa", "Ocho pinturas, tres llantas y luces",
                             "Cuatro cámaras para conducir, recorrido y modo foto", "Path tracing en tiempo real y hora del día"},
                            rgba(24, 92, 74),
                            TemplateArt::Photo,
                            {}},
            build};
}

}  // namespace cramion::editor::templates
