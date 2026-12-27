// Plantilla "mundo": un valle de bosque con su rio, para recorrerlo a pie.
//
// Todo sale de la forma del rio (TemplateWorldValley.h): el relieve, que suelo
// hay en cada sitio, donde crece cada arbol y donde estan las rocas. El color
// del agua es el que dan los taninos de las hojas (WaterOptics.h), y la luz, la
// del sol a esa hora, ese dia y en esa latitud (componente Ambiente).
#include "TemplateBuilder.h"
#include "TemplateWorldValley.h"

#include <CramionCore/asset/AssetManager.h>
#include <CramionCore/asset/Importer.h>
#include <CramionCore/ecs/ComponentPresets.h>
#include <CramionCore/environment/Environment.h>
#include <CramionCore/terrain/GroundLibrary.h>
#include <CramionCore/terrain/TerrainGenerator.h>
#include <CramionCore/terrain/TerrainTools.h>
#include <CramionCore/water/WaterOptics.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <random>
#include <stdexcept>
#include <thread>

namespace cramion::editor::templates {
namespace {

constexpr const char* kId = "mundo";

// --- El terreno ---
constexpr float kSize = 2048.0f;   // m por lado
constexpr int kVertices = 2049;    // uno por metro: la orilla se dibuja con ellos
constexpr int kWeights = 2048;
constexpr float kRange = 470.0f;   // m que valen las alturas de 0 a 1
constexpr float kBottom = -14.0f;  // m del 0
constexpr float kHalf = kSize * 0.5f;

// Las ocho capas del suelo.
enum GroundLayer { kGrass = 0, kLitter, kEarth, kRock, kSand, kPebbles, kMoss, kMud };

float smooth(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
float mix(float a, float b, float t) { return a + (b - a) * t; }

// Filas en paralelo.
template <class F>
void eachRow(int count, F&& row) {
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
    std::atomic<int> next{0};
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t) {
        pool.emplace_back([&] {
            for (int i = next.fetch_add(1); i < count; i = next.fetch_add(1)) row(i);
        });
    }
    for (std::thread& t : pool) t.join();
}

// --- Relieve ---------------------------------------------------------------------------
// Tres tamanos: el valle entero a 4 m por punto, con mucha lluvia (de ahi salen
// las vaguadas), y luego a 2 y a 1 m, cada vez con menos. Cerca del rio manda su
// forma: si no, los sedimentos taparian el cauce.

std::vector<float> enlarge(const std::vector<float>& small, int n, int to) {
    std::vector<float> out(static_cast<std::size_t>(to) * static_cast<std::size_t>(to));
    const auto at = [&](int x, int y) {
        return small[static_cast<std::size_t>(std::clamp(y, 0, n - 1)) * static_cast<std::size_t>(n) +
                     static_cast<std::size_t>(std::clamp(x, 0, n - 1))];
    };
    const auto cubic = [](float a, float b, float c, float d, float t) {
        return b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
    };
    eachRow(to, [&](int y) {
        const float v = static_cast<float>(y) * static_cast<float>(n - 1) / static_cast<float>(to - 1);
        const int iy = static_cast<int>(v);
        const float fy = v - static_cast<float>(iy);
        for (int x = 0; x < to; ++x) {
            const float u = static_cast<float>(x) * static_cast<float>(n - 1) / static_cast<float>(to - 1);
            const int ix = static_cast<int>(u);
            const float fx = u - static_cast<float>(ix);
            float rows[4];
            for (int k = 0; k < 4; ++k) {
                rows[k] = cubic(at(ix - 1, iy - 1 + k), at(ix, iy - 1 + k), at(ix + 1, iy - 1 + k), at(ix + 2, iy - 1 + k), fx);
            }
            out[static_cast<std::size_t>(y) * static_cast<std::size_t>(to) + static_cast<std::size_t>(x)] =
                cubic(rows[0], rows[1], rows[2], rows[3], fy);
        }
    });
    return out;
}

std::vector<float> carve(const Valley& valley) {
    struct Level {
        int resolution;
        float rain;
        float strength;
        float detail;  // m de relieve menudo que se anade antes de la lluvia
        float detail_size;
    };
    constexpr std::array<Level, 3> kLevels = {{{513, 1.5f, 0.62f, 0.0f, 1.0f}, {1025, 0.55f, 0.5f, 2.6f, 26.0f}, {kVertices, 0.22f, 0.35f, 0.7f, 8.0f}}};
    std::vector<float> heights;
    int before = 0;
    std::uint32_t seed = 11;
    for (const Level& level : kLevels) {
        const int n = level.resolution;
        const float cell = kSize / static_cast<float>(n - 1);
        std::vector<ValleyPoint> shape(static_cast<std::size_t>(n) * static_cast<std::size_t>(n));
        std::vector<float> now = heights.empty() ? std::vector<float>(shape.size()) : enlarge(heights, before, n);
        const bool first = heights.empty();
        eachRow(n, [&](int y) {
            for (int x = 0; x < n; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(n) + static_cast<std::size_t>(x);
                const float wx = static_cast<float>(x) * cell - kHalf;
                const float wz = static_cast<float>(y) * cell - kHalf;
                shape[i] = valley.at(wx, wz);
                if (first) now[i] = (shape[i].ground - kBottom) / kRange;
                const float up = smooth(10.0f, 60.0f, shape[i].edge - shape[i].plain);
                now[i] += level.detail / kRange * up * valleyFbm(wx / level.detail_size, wz / level.detail_size, 4);
            }
        });
        terrain::ErosionSettings erosion;
        erosion.size = kSize;
        erosion.height = kRange;
        erosion.water = level.rain;
        erosion.strength = level.strength;
        erosion.thermal = 0.25f;
        erosion.talus = 47.0f;
        erosion.seed = seed += 17;
        terrain::erodeHeights(now, n, erosion);
        eachRow(n, [&](int y) {
            for (int x = 0; x < n; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(n) + static_cast<std::size_t>(x);
                const ValleyPoint& p = shape[i];
                const float river = 1.0f - smooth(p.plain * 0.55f, p.plain + 24.0f, p.edge);
                now[i] = std::clamp(mix(now[i], (p.ground - kBottom) / kRange, river), 0.0f, 1.0f);
            }
        });
        heights = std::move(now);
        before = n;
    }
    return heights;
}

// --- Suelo ------------------------------------------------------------------------------

terrain::GroundSet valleyGround() {
    const auto pick = [](std::string name, std::string first, std::string second, float amount, const Vec3& tint = Vec3{1.0f, 1.0f, 1.0f}) {
        return terrain::GroundLayerPick{std::move(name), std::move(first), std::move(second), amount, tint};
    };
    terrain::GroundSet set;
    set.id = "valle";
    set.name = "Valle de bosque";
    set.layers = {pick("Hierba", "Hierba", "MusgoHojas", 0.40f, Vec3{0.80f, 0.86f, 0.74f}),
                  pick("Hojarasca", "TierraRamas", "MusgoHojas", 0.42f, Vec3{0.78f, 0.76f, 0.72f}),
                  pick("Tierra", "Tierra", "TierraPiedras", 0.45f, Vec3{0.70f, 0.72f, 0.70f}),
                  pick("Roca", "RocaMusgo", "Roca", 0.42f),
                  pick("Arena mojada", "ArenaMojada", "Barro", 0.30f),
                  pick("Cantos", "Canto", "Grava", 0.30f, Vec3{0.92f, 0.88f, 0.80f}),
                  pick("Musgo", "MusgoHojas", "HierbaRala", 0.25f),
                  pick("Barro", "Barro", "MusgoHojas", 0.30f, Vec3{0.85f, 0.82f, 0.78f})};
    return set;
}

void paint(const Valley& valley, const terrain::Terrain& terrain, const Vec3& origin, terrain::TerrainData& data) {
    eachRow(kWeights, [&](int y) {
        for (int x = 0; x < kWeights; ++x) {
            const float wx = (static_cast<float>(x) + 0.5f) / static_cast<float>(kWeights) * kSize - kHalf;
            const float wz = (static_cast<float>(y) + 0.5f) / static_cast<float>(kWeights) * kSize - kHalf;
            const ValleyPoint p = valley.at(wx, wz);
            const float above = terrain::heightAt(data, terrain, origin, wx, wz) - p.water;  // m sobre el agua
            const Vec3 normal = terrain::normalAt(data, terrain, origin, wx, wz);
            const float slope = std::acos(std::clamp(normal.y, -1.0f, 1.0f)) * 57.29578f;
            const float small = valleyFbm(wx / 5.0f, wz / 5.0f, 3);
            const float patch = valleyFbm(wx / 13.0f + 4.0f, wz / 13.0f, 3);
            const float broad = valleyFbm(wx / 47.0f, wz / 47.0f + 9.0f, 3);
            const float bar = smooth(0.48f, 0.2f, p.outer);
            const float cut = smooth(0.55f, 0.85f, p.outer);

            // Los cantos: el lecho y lo que el rio cubre en las crecidas.
            const float reach = mix(0.32f, 0.98f, bar) * mix(1.0f, 0.45f, cut);
            // (La hierba no acaba en una raya: se va metiendo entre los cantos.)
            float river = p.edge < 45.0f ? 1.0f - smooth(reach * 0.40f, reach * 1.15f, above + 0.42f * patch + 0.26f * small) : 0.0f;
            // Arena y limo en el fondo de las pozas y a retales en la playa.
            const float silt = std::max(smooth(-1.0f, -2.3f, above) * (0.55f + 0.5f * broad),
                                        smooth(0.18f, 0.5f, patch) * smooth(-0.35f, 0.1f, above) * bar * 0.85f);
            const float sand = river * std::clamp(silt, 0.0f, 0.95f);
            const float pebbles = river - sand;
            float rest = 1.0f - river;

            const float rock = rest * smooth(39.0f, 49.0f, slope + 7.0f * patch + 3.0f * small) * smooth(1.0f, 4.0f, above);
            rest -= rock;
            // El talud que se come el rio, y algun claro de tierra.
            const float bare = cut * smooth(1.75f, 1.2f, above) * smooth(-0.6f, 0.0f, above) * (0.75f + 0.4f * small) * (p.edge < 6.0f ? 1.0f : 0.0f);
            const float earth = rest * std::clamp(std::max(bare, smooth(0.42f, 0.75f, broad) * 0.30f), 0.0f, 0.95f);
            rest -= earth;
            const float wet = rest * smooth(0.55f, 0.12f, above) * (1.0f - bar) * 0.55f;
            rest -= wet;

            // Bajo los arboles, hojas; en la vega, hierba. Entre ellas, claros.
            const float forest = smooth(-7.0f, 15.0f, p.edge - p.plain + 10.0f * broad);
            const float clearing = smooth(0.05f, 0.42f, patch + 0.35f * broad) * 0.62f;
            const float under = rest * forest * (1.0f - clearing);
            const float moss = under * std::clamp(0.28f + 0.55f * small + 0.3f * broad, 0.0f, 0.8f);
            const float litter = under - moss;
            const float grass = rest - under;

            const std::array<float, 8> weights = {grass, litter, earth, rock, sand, pebbles, moss, wet};
            int left = 255;
            int widest = 0;
            std::array<int, 8> bytes{};
            for (int i = 0; i < 8; ++i) {
                bytes[static_cast<std::size_t>(i)] = std::clamp(static_cast<int>(weights[static_cast<std::size_t>(i)] * 255.0f + 0.5f), 0, 255);
                left -= bytes[static_cast<std::size_t>(i)];
                if (bytes[static_cast<std::size_t>(i)] > bytes[static_cast<std::size_t>(widest)]) widest = i;
            }
            bytes[static_cast<std::size_t>(widest)] = std::clamp(bytes[static_cast<std::size_t>(widest)] + left, 0, 255);
            for (int i = 0; i < 8; ++i) {
                *data.weightPtr(i, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) =
                    static_cast<std::uint8_t>(bytes[static_cast<std::size_t>(i)]);
            }
        }
    });
    data.markAll();
}

// --- Rocas y troncos ----------------------------------------------------------------------

struct Piece {
    assets::AssetRef model{{}, assets::AssetType::Model};
    int part = 0;
    Vec3 low{};
    Vec3 high{};
    float tall() const { return high.y - low.y; }
};

std::vector<Piece> importPieces(Builder& b, const std::string& name) {
    const std::filesystem::path source = resource(kId, std::filesystem::path("Modelos") / name / (name + ".gltf"));
    if (source.empty()) throw std::runtime_error("falta plantillas/mundo/Modelos/" + name);
    assets::ModelImportSettings settings;
    settings.combine_meshes = false;  // cada roca del juego, por su lado
    const assets::ImportResult result = assets::importModel(source, b.project.assetsFolder() / "Modelos", settings);
    if (!result.ok) throw std::runtime_error(name + ": " + result.message);
    const std::shared_ptr<assets::ModelAsset> model =
        assets::AssetManager::readModelGeometry(result.info.uuid, result.info.path, name);
    if (!model || model->parts.empty()) throw std::runtime_error("no se pudo leer " + name);
    std::vector<Piece> pieces;
    for (std::size_t i = 0; i < model->parts.size(); ++i) {
        const auto& part = model->parts[i];
        if (!part || part->vertices.empty()) continue;
        Piece piece;
        piece.model.uuid = result.info.uuid;
        piece.part = static_cast<int>(i);
        piece.low = piece.high = part->vertices[0].position;
        for (const asset::SkinnedVertex& v : part->vertices) {
            piece.low = Vec3{std::min(piece.low.x, v.position.x), std::min(piece.low.y, v.position.y), std::min(piece.low.z, v.position.z)};
            piece.high = Vec3{std::max(piece.high.x, v.position.x), std::max(piece.high.y, v.position.y), std::max(piece.high.z, v.position.z)};
        }
        pieces.push_back(piece);
    }
    return pieces;
}

struct Scatter {
    Builder& b;
    const Valley& valley;
    const terrain::Terrain& terrain;
    const terrain::TerrainData& data;
    Vec3 origin;
    ecs::Entity group;
    std::mt19937 rng{20261226u};
    int placed = 0;

    float random(float from, float to) { return std::uniform_real_distribution<float>(from, to)(rng); }
    float groundAt(const Vec2& p) const { return terrain::heightAt(data, terrain, origin, p.x, p.y); }

    // `buried`: parte de su alto que queda dentro del suelo.
    ecs::Entity put(const std::string& name, const Piece& piece, const Vec2& at, float scale, float yaw, float buried, float tilt = 0.0f,
                    bool solid = true) {
        ecs::Entity e = b.world.create(name + " " + std::to_string(++placed), group);
        const float base = groundAt(at) - piece.low.y * scale - piece.tall() * scale * buried;
        e.setWorldPosition(Vec3{at.x, base, at.y});
        e.setLocalEulerDegrees(Vec3{random(-tilt, tilt), yaw, random(-tilt, tilt)});
        e.setLocalScale(Vec3{scale, scale, scale});
        ecs::MeshRenderer& renderer = e.add<ecs::MeshRenderer>();
        renderer.model = piece.model;
        renderer.part = piece.part;
        if (solid) e.add<physics::MeshCollider>();
        return e;
    }
    // De frente al rio (el +Z del modelo hacia el eje).
    float towardRiver(float along, float side) const {
        const Vec2 from = valley.place(along, side);
        const Vec2 to = valley.nodeAt(along).position;
        return std::atan2(to.x - from.x, to.y - from.y) * 57.29578f;
    }
};

void scatterRocks(Scatter& s, float start) {
    std::vector<Piece> brown = importPieces(s.b, "rock_moss_set_01");
    const std::vector<Piece> small = importPieces(s.b, "rock_moss_set_02");
    if (brown.size() > 2) brown.erase(brown.begin() + 2);  // un sillar: parece cortado a mano
    const std::vector<Piece> face = importPieces(s.b, "rock_face_01");
    const std::vector<Piece> ledge = importPieces(s.b, "rock_face_02");
    const std::vector<Piece> trunk = importPieces(s.b, "dead_tree_trunk_02");
    const std::vector<Piece> stump = importPieces(s.b, "tree_stump_01");
    const std::vector<Piece> branches = importPieces(s.b, "dry_branches_medium_01");
    const auto any = [&](const std::vector<Piece>& from) -> const Piece& {
        return from[static_cast<std::size_t>(s.rng() % from.size())];
    };

    // A grupos, como las deja una crecida: una grande y las que se paran detras.
    const float length = s.valley.nodes().back().along;
    for (float along = 80.0f; along < length - 80.0f;) {
        const bool close = std::abs(along - start) < 260.0f;
        along += s.random(5.0f, 13.0f) * (close ? 1.0f : 2.4f);
        const Valley::Node node = s.valley.nodeAt(along);
        const float hand = s.rng() % 2 == 0 ? 1.0f : -1.0f;
        const float outer = 0.5f + 0.5f * node.bend * hand;
        // En la orilla de fuera, al pie del talud; en la de dentro, por la playa; en el rapido, en medio.
        const bool ford = std::abs(node.bend) < 0.2f && s.random(0.0f, 1.0f) < 0.55f;
        const float edge = ford ? s.random(-node.half * 0.95f, 0.5f) : outer > 0.6f ? s.random(-2.6f, 0.8f) : s.random(-4.0f, 5.0f);
        const Vec2 center = s.valley.place(along, hand * (node.half + edge));
        const float big = s.random(0.55f, 1.0f) * (outer > 0.6f ? 1.35f : 1.0f) * (ford ? 0.8f : 1.0f);
        // Casi todas grises, como los cantos; alguna parda, con su musgo.
        const bool grey = s.random(0.0f, 1.0f) < 0.72f;
        s.put("Roca", any(grey ? small : brown), center, grey ? big * 1.55f : big * 0.9f, s.random(0.0f, 360.0f), s.random(0.30f, 0.52f),
              17.0f);
        const int more = 1 + static_cast<int>(s.rng() % (close ? 5u : 3u));
        for (int i = 0; i < more; ++i) {
            const float angle = s.random(0.0f, 6.2831853f);
            const float away = s.random(0.9f, 3.4f) * (0.5f + big);
            const Vec2 at{center.x + std::cos(angle) * away, center.y + std::sin(angle) * away};
            s.put("Piedra", any(small), at, s.random(0.22f, 0.72f), s.random(0.0f, 360.0f), s.random(0.18f, 0.45f), 16.0f, close);
        }
    }
    // Paredes de pizarra donde la ladera llega al agua.
    for (float along = 60.0f; along < length - 60.0f; along += 9.0f) {
        const Valley::Node node = s.valley.nodeAt(along);
        if (std::abs(node.bend) < 0.55f) continue;
        const float hand = node.bend > 0.0f ? 1.0f : -1.0f;
        const float side = hand * (node.half + s.random(0.6f, 3.4f));
        const Piece& piece = s.rng() % 3 == 0 ? ledge.front() : face.front();
        s.put("Pared", piece, s.valley.place(along, side), s.random(0.62f, 1.05f), s.towardRiver(along, side) + s.random(-24.0f, 24.0f),
              s.random(0.30f, 0.5f), 7.0f);
        along += s.random(4.0f, 34.0f);
    }
    // Lo que trae la corriente: troncos varados en las playas y ramas secas.
    for (float along = 130.0f; along < length - 130.0f; along += s.random(55.0f, 120.0f)) {
        const Valley::Node node = s.valley.nodeAt(along);
        const float hand = node.bend > 0.0f ? -1.0f : 1.0f;  // la de dentro
        s.put("Tronco", trunk.front(), s.valley.place(along, hand * (node.half + s.random(-0.6f, 3.0f))), s.random(0.85f, 1.5f),
              s.random(0.0f, 360.0f), 0.20f, 5.0f);
        for (int i = 0; i < 3; ++i) {
            s.put("Rama", any(branches), s.valley.place(along + s.random(-9.0f, 9.0f), hand * (node.half + s.random(0.6f, 7.0f))),
                  s.random(0.8f, 1.7f), s.random(0.0f, 360.0f), 0.12f, 6.0f, false);
        }
    }
    for (float along = 100.0f; along < length - 100.0f; along += s.random(40.0f, 90.0f)) {
        const Valley::Node node = s.valley.nodeAt(along);
        const float hand = s.rng() % 2 == 0 ? 1.0f : -1.0f;
        s.put("Tocon", stump.front(), s.valley.place(along, hand * (node.half + s.random(9.0f, 26.0f))), s.random(0.8f, 1.35f),
              s.random(0.0f, 360.0f), 0.22f, 4.0f);
    }
}

// --- La escena ----------------------------------------------------------------------------

void buildWorld(project::ProjectInfo& project) {
    Builder b(project);
    b.world.setSceneUuid(Uuid::generate());
    ecs::populateDefaultScene(b.world);
    b.scripts(kId);

    const Valley valley(kHalf);

    // --- Terreno ---
    terrain::Terrain comp;
    comp.data = "Terrains/Valle.crterrain";
    comp.size = kSize;
    comp.height = kRange;
    comp.resolution = kVertices;
    comp.splat_resolution = kWeights;
    const terrain::GroundSet ground = valleyGround();
    const std::string folder = "Terrains/Suelos";
    if (!terrain::copyGroundTextures(ground, groundLibrary().string(), (project.assetsFolder() / folder).string())) {
        throw std::runtime_error("no se pudieron copiar las fotos del suelo");
    }
    comp.layers = terrain::groundLayers(ground, folder);
    comp.height_blend = true;  // las piedras asoman entre la hierba, no se funden
    comp.blend_contrast = 0.55f;
    const Vec3 origin{-kHalf, kBottom, -kHalf};
    terrain::TerrainData data;
    data.create(kVertices, kWeights, 0.0f);
    data.heights() = carve(valley);
    paint(valley, comp, origin, data);
    const std::filesystem::path file = project.assetsFolder() / comp.data;
    std::filesystem::create_directories(file.parent_path());
    if (!data.save(file)) throw std::runtime_error("no se pudo guardar el terreno");

    ecs::Entity land = b.world.create("Valle");
    land.setWorldPosition(origin);
    land.add<terrain::Terrain>() = comp;
    {
        foliage::Grass& grass = land.add<foliage::Grass>();
        grass.layer = kGrass;
        grass.dry_layer = -1;
        grass.threshold = 0.28f;
        grass.density = 560.0f;
        grass.height = 0.46f;
        grass.height_variation = 0.6f;
        grass.max_distance = 95.0f;
        grass.far_distance = 190.0f;
        grass.base_color = Vec3{0.11f, 0.17f, 0.05f};
        grass.tip_color = Vec3{0.25f, 0.36f, 0.10f};
        grass.dry_color = Vec3{0.42f, 0.38f, 0.20f};
        grass.color_variation = 0.32f;
        grass.moisture = 0.72f;
        grass.plant_density = 3.4f;
        grass.mix = foliage::GrassMix::Species;
        grass.species = foliage::grassPreset(foliage::GrassPreset::Riverside);
        using K = asset::PlantKind;
        grass.setSpecies(K::Nettle, {true, 1.7f, 1.1f});
        grass.setSpecies(K::Fern, {true, 1.2f, 1.0f});
        grass.setSpecies(K::Bracken, {true, 0.9f, 1.0f});
        grass.setSpecies(K::Broadleaf, {true, 1.2f, 1.1f});
        grass.setSpecies(K::Bramble, {true, 0.9f, 1.0f});
        grass.setSpecies(K::Hawthorn, {true, 0.5f, 1.0f});
        grass.setSpecies(K::Cattail, {true, 0.35f, 0.9f});
        grass.setSpecies(K::Reed, {true, 0.4f, 0.9f});
        // Los cantos sueltos de la playa, sobre los de la foto y de su color.
        grass.setSpecies(K::Stones, {true, 2.2f, 0.55f});
        grass.setSpecies(K::Pebbles, {true, 2.2f, 1.5f});
        grass.stone_layer = kPebbles;
        grass.stone_tint = Vec3{1.5f, 1.42f, 1.3f};
    }

    // --- El rio ---
    ecs::Entity river = b.world.create("Rio");
    {
        water::WaterBody body = water::riverPreset();
        const water::NaturalWater* forest = water::findNaturalWater("bosque");
        body.tannin = forest->content.tannin;
        body.sediment = forest->content.sediment;
        body.algae = forest->content.algae;
        body.flow_speed = 0.75f;
        body.wave_height = 0.018f;
        body.wavelength = 1.7f;
        body.detail = 1.0f;
        body.roughness = 0.03f;
        body.foam = 0.55f;
        body.shore_foam = 0.12f;
        body.contact_foam = 0.6f;
        body.caustics = 0.8f;
        body.points.clear();
        for (const Valley::Node& node : valley.nodes()) {
            if (std::abs(node.position.y) > kHalf - 2.0f) continue;
            if (!body.points.empty() && node.along - 14.0f < body.points.back().width) {
                // (la anchura guarda de momento a que altura del rio esta: se cambia abajo)
                continue;
            }
            body.points.push_back({Vec3{node.position.x, valley.waterAt(node.position.y), node.position.y}, node.along});
        }
        for (water::RiverPoint& point : body.points) point.width = 2.0f * (valley.nodeAt(point.width).half + 9.0f);
        river.add<water::WaterBody>() = body;
    }

    // --- Donde se empieza: en la playa de una curva, mirando rio abajo ---
    float start = 0.0f;
    for (const Valley::Node& node : valley.nodes()) {
        if (node.position.y >= -300.0f) {
            start = node.along;
            break;
        }
    }
    const float inner = valley.nodeAt(start).bend > 0.0f ? -1.0f : 1.0f;
    const Vec2 spot = valley.place(start, inner * (valley.nodeAt(start).half + 2.4f));
    const Vec2 ahead = valley.nodeAt(start + 95.0f).position;
    const float spot_ground = terrain::heightAt(data, comp, origin, spot.x, spot.y);
    const float yaw = std::atan2(-(ahead.x - spot.x), -(ahead.y - spot.y)) * 57.29578f;  // el frente es -Z

    // --- Bosque: robles y abedules en las laderas; sauces, alamos y abedules en la vega ---
    const Vec3 clear{spot.x, spot_ground, spot.y};
    {
        ecs::Entity slopes = b.world.create("Bosque de las laderas");
        foliage::Foliage& f = slopes.add<foliage::Foliage>();
        f.area = kSize;
        f.density = 430.0f;
        f.seed = 7;
        f.species1 = 2;  // roble
        f.species2 = 3;  // abedul
        f.species3 = 1;  // abeto
        f.pine = 0.62f;
        f.oak = 0.24f;
        f.birch = 0.14f;
        f.min_scale = 0.62f;
        f.max_scale = 1.3f;
        f.min_height = 3.1f;
        f.max_slope = 47.0f;
        f.lod1_distance = 70.0f;
        f.lod2_distance = 420.0f;
        f.max_distance = 3000.0f;
        f.shadow_distance = 170.0f;
        f.clearings.push_back({clear, 9.0f});
    }
    {
        ecs::Entity bank = b.world.create("Arboles de la ribera");
        foliage::Foliage& f = bank.add<foliage::Foliage>();
        f.area = kSize;
        f.density = 165.0f;
        f.seed = 23;
        f.species1 = 5;  // sauce
        f.species2 = 8;  // alamo
        f.species3 = 3;  // abedul
        f.pine = 0.34f;
        f.oak = 0.26f;
        f.birch = 0.40f;
        f.min_scale = 0.5f;
        f.max_scale = 1.1f;
        f.min_height = 1.05f;
        f.max_height = 3.1f;
        f.max_slope = 30.0f;
        f.lod1_distance = 70.0f;
        f.shadow_distance = 170.0f;
        f.tree_seed = 5;
        f.clearings.push_back({clear, 13.0f});
    }

    // --- Rocas y troncos ---
    ecs::Entity rocks = b.world.create("Rocas y troncos");
    Scatter scatter{b, valley, comp, data, origin, rocks};
    scatterRocks(scatter, start);

    // --- Luz: la de un 12 de junio por la manana ---
    if (ecs::Entity sun = b.world.findByName("Directional Light"); sun.valid()) sun.get<ecs::Light>().csm_distance = 0.0f;
    ecs::Entity ambient = b.world.findByName("Entorno");
    {
        const std::vector<ecs::ComponentPreset> presets = ecs::builtinPresets("PostProcessing");
        const ecs::ComponentPreset* photo = ecs::findPreset(presets, "Fotorrealista");
        std::string error;
        if (photo == nullptr || !ecs::applyPreset(b.world, ambient, *photo, &error)) {
            throw std::runtime_error("no se pudo aplicar el preset Fotorrealista: " + error);
        }
        gfx::PostProcessSettings& post = ambient.get<ecs::PostProcessing>().settings;
        // Aire limpio, como a media manana: la niebla la trae el clima (y se rompe en bancos sobre el rio).
        post.fog_height_falloff = 0.02f;
        post.fog_banks = 0.55f;
        post.fog_bank_size = 120.0f;
        post.exposure_compensation = -0.35f;  // las laderas en sombra, oscuras, como las expone una camara
        environment::Environment& env = ambient.add<environment::Environment>();
        env.extra_clouds = 0.16f;  // cielo azul con cumulos sueltos
        env.time_of_day = 10.4f;
        env.day = 12;
        env.month = 6;
        env.latitude = 43.0f;
        env.wind_strength = 0.8f;
        env.audio_volume = 0.7f;
    }

    // --- El paseante ---
    ecs::Entity walker = b.world.create("Caminante");
    walker.setWorldPosition(Vec3{spot.x, spot_ground + 0.1f, spot.y});
    walker.setLocalEulerDegrees(Vec3{0.0f, yaw, 0.0f});
    {
        physics::CharacterController& body = walker.add<physics::CharacterController>();
        body.height = 1.8f;
        body.radius = 0.3f;
        body.center = Vec3{0.0f, 0.9f, 0.0f};
        body.slope_limit = 52.0f;
        body.step_offset = 0.45f;
        body.keyboard = false;
        body.rotate_to_movement = false;
        body.walk_speed = 1.9f;
        body.run_speed = 5.2f;
        body.acceleration = 14.0f;
    }
    Builder::attach(walker, "Caminante.cpp");
    ecs::Entity camera = b.world.findByName("Main Camera");
    camera.setWorldPosition(Vec3{spot.x, spot_ground + 1.7f, spot.y});
    camera.setLocalEulerDegrees(Vec3{-3.0f, yaw, 0.0f});
    camera.get<ecs::Camera>().fov = 58.0f;
    camera.get<ecs::Camera>().far_plane = 4500.0f;
    camera.add<audio::AudioListener>();
    Builder::attach(camera, "Paseo.cpp");

    // --- Lo que se oye ---
    copyResource(kId, "Audio", project.assetsFolder() / "Audio");
    ecs::Entity murmur = b.world.create("Sonido del rio");  // Paseo.cpp lo lleva al punto mas cercano
    murmur.setWorldPosition(Vec3{ahead.x, 0.0f, ahead.y});
    {
        audio::AudioSource& source = murmur.add<audio::AudioSource>();
        source.clip = "Audio/rio.wav";
        source.loop = true;
        source.volume = 0.75f;
        source.min_distance = 7.0f;
        source.max_distance = 130.0f;
        source.occlusion = false;
        source.bus = "Ambiente";
    }

    // --- La ayuda, abajo ---
    {
        ecs::Entity canvas = b.world.create("HUD");
        canvas.add<ui::Canvas>();
        ecs::Entity help = b.world.create("Ayuda", canvas);
        ui::RectTransform& rect = help.add<ui::RectTransform>();
        rect.anchor_min = Vec2{0.0f, 1.0f};
        rect.anchor_max = Vec2{1.0f, 1.0f};
        rect.pivot = Vec2{0.5f, 1.0f};
        rect.position = Vec2{0.0f, -26.0f};
        rect.size = Vec2{-80.0f, 40.0f};
        ui::Text& text = help.add<ui::Text>();
        text.text = "";
        text.font_size = 22.0f;
        text.h_align = ui::HAlign::Center;
        text.v_align = ui::VAlign::Bottom;
        text.shadow = true;
    }

    // (Con el pipeline PSX, tecla P: la niebla mas lejos que la de fabrica, que
    // aqui dejaba sin ver la otra ladera.)
    b.graphics(60, true, "psx_fog_start=60\npsx_fog_end=420\n");
    b.save("Main");
}

}  // namespace

BuiltInTemplate worldTemplate() {
    return {ProjectTemplate{
                kId, "Mundo: valle del río", "Integradas",
                "Un valle de bosque de 2 × 2 km para recorrerlo a pie: su río con el color de verdad (ámbar donde cubre poco, casi "
                "negro en las pozas), laderas con cientos de miles de árboles, rocas escaneadas y la luz del sol a cualquier hora.",
                {"Terreno de 2 km tallado por el río", "Agua con color natural: taninos y sedimento", "Bosque, ribera y sotobosque",
                 "Rocas y troncos escaneados (CC0)", "Hora, clima y estaciones", "Paseo a pie y vuelo de cámara"},
                rgba(74, 122, 58), TemplateArt::Photo, {}},
            buildWorld};
}

}  // namespace cramion::editor::templates
