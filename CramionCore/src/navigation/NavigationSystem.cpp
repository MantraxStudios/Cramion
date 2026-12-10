// Sistema de navegacion: Recast (genera la malla), Detour (consultas) y
// DetourCrowd (agentes que se esquivan), como el RecastNavMesh de Unreal.
//
// Malla por baldosas (tiles) en una rejilla fija del mundo (origen 0, lado
// cell_size * tile_size). Cada frame:
//
//   1. Fuentes: cada entidad con colision estatica tiene una firma (matriz de
//      mundo + datos de sus colliders). Si cambia, sus triangulos se
//      recalculan y se marcan sucias las baldosas de su caja vieja y nueva.
//      Igual los volumenes (NavMeshBounds), los modificadores y los enlaces.
//   2. Baldosas sucias: se juntan sus triangulos (hilo principal, solo los
//      de esa baldosa gracias a los "cubos" por baldosa de cada fuente) y se
//      mandan a los hilos de fondo, que hacen la tuberia de Recast y
//      devuelven los datos de Detour.
//   3. Las terminadas se meten en el dtNavMesh (hilo principal: ahi viven las
//      consultas y los agentes, sin cerrojos).
//   4. Agentes: DetourCrowd, y el resultado a los Transform (o a la
//      velocidad de su Rigidbody).
//
// Una baldosa que se ensucia mientras se genera se vuelve a lanzar al
// terminar (su resultado viejo se tira): siempre gana la ultima version.
//
// 3.0 (sin tipos extra, areas, enlaces ni .crnav todo va como antes):
//   - Tipos de agente: una capa (Layer) por tipo, cada una con su dtNavMesh,
//     su consulta y su multitud. La escena observada (fuentes, volumenes,
//     modificadores, enlaces) y la cola de baldosas son comunes: un trabajo
//     junta la geometria una vez y genera la baldosa de todos los tipos.
//   - Areas: area de Detour = indice del area (el suelo, 0, sigue siendo
//     RC_WALKABLE_AREA) y banderas = 1 << indice (la mascara de cada agente).
//     Las areas 16..62 son los costes propios de los enlaces (kLinkCosts).
//   - Enlaces (NavMeshLink): conexiones fuera de malla de Detour, guardadas
//     en la baldosa de su inicio. Los agentes las cruzan con LinkMove (en
//     linea recta a su velocidad) y no con la animacion de DetourCrowd, que
//     no avisa al empezar ni al acabar y cruza al instante los verticales.
//   - Horneado (.crnav): cada baldosa guardada lleva el hash estable de sus
//     entradas (tileInputs + layerTileHash). Al lanzar una baldosa, si lo
//     leido tiene una con el mismo hash, se carga sin generar.

#include "CramionCore/navigation/Navigation.h"
#include <CramionFX/core/Vfs.h>

#include "CramionCore/cvar/CVar.h"
#include "CramionCore/ecs/Components.h"
#include "CramionCore/navigation/NavMeshFile.h"
#include "CramionCore/physics/PhysicsComponents.h"
#include "CramionCore/physics/PhysicsSystem.h"
#include "CramionCore/terrain/Terrain.h"

#include <CramionFX/asset/Model.h>

#include <DetourCommon.h>
#include <DetourCrowd.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iostream>
#include <limits>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace cramion::navigation {

using core::Mat4;
using core::Vec3;
using core::Vec4;

namespace {

// Areas de Recast/Detour: el suelo es RC_WALKABLE_AREA (63, como siempre),
// Evitar el 1 y las del proyecto su indice (2..15). Banderas: 1 << indice.
constexpr unsigned char kAreaGround = RC_WALKABLE_AREA;  // 63
constexpr unsigned char kAreaAvoid = 1;
// Enlaces con coste propio: areas 16..62, una por escalon de esta escala (el
// coste se redondea al mas cercano). Asi el area de un poligono horneado solo
// depende de su enlace y no del resto de la escena.
constexpr unsigned char kFirstLinkCostArea = 16;
constexpr std::array<float, 47> kLinkCosts = {
    0.0f,  0.1f,  0.25f, 0.5f,  0.75f, 1.0f,   1.25f,  1.5f,   1.75f,  2.0f,   2.5f,   3.0f,
    3.5f,  4.0f,  4.5f,  5.0f,  6.0f,  7.0f,   8.0f,   9.0f,   10.0f,  12.0f,  14.0f,  16.0f,
    18.0f, 20.0f, 25.0f, 30.0f, 35.0f, 40.0f,  45.0f,  50.0f,  60.0f,  70.0f,  80.0f,  90.0f,
    100.0f, 125.0f, 150.0f, 175.0f, 200.0f, 250.0f, 300.0f, 400.0f, 500.0f, 750.0f, 1000.0f};
static_assert(static_cast<int>(kFirstLinkCostArea) + static_cast<int>(kLinkCosts.size()) == RC_WALKABLE_AREA,
              "areas de coste de enlace: 16..62");
// Sube si cambia lo que sale de una baldosa (buildTile): los .crnav de antes
// dejan de valer y sus baldosas se generan.
constexpr std::uint64_t kBuilderVersion = 1;
constexpr int kMaxAgentTypes = 16;
constexpr std::size_t kMaxLinkEvents = 1024;
constexpr float kBig = 1.0e7f;
// Mallas grandes: se espera a que dejen de moverse (arrastrarlas con el gizmo
// no relanza sus baldosas en cada frame).
constexpr std::size_t kSettleTriangles = 20000;
constexpr float kSettleSeconds = 0.2f;
// Tiempo del hilo principal por frame para juntar geometria de baldosas (los
// terrenos, con nav.AsyncTerrainGather, se juntan en los hilos de fondo).
constexpr double kGatherBudgetMs = 4.0;

cvar::CVar<bool> g_async_terrain_gather("nav.AsyncTerrainGather", true,
                                        "Los triangulos de los terrenos de cada baldosa se sacan en los hilos de "
                                        "la navegacion (de un snapshot de las alturas), no en el hilo principal",
                                        cvar::Saved);
// 3.0: la malla horneada (<escena>.crnav). Apagado, todo se genera como antes
// de hornear (para comparar o si un .crnav diera problemas).
cvar::CVar<bool> g_use_baked_mesh("nav.UseBakedMesh", true,
                                  "Las baldosas de la malla horneada (<escena>.crnav) cuyas entradas no cambiaron se "
                                  "cargan sin generar; desactivado, la malla se genera siempre",
                                  cvar::Saved);
// Por encima del suelo al dibujar la malla (como el DrawOffset de Unreal).
constexpr float kDrawOffset = 0.06f;

unsigned char recastArea(int area) {
    return area <= 0 || area >= kNavAreaCount ? kAreaGround : static_cast<unsigned char>(area);
}

// Indice del area (0..15) de un area de Detour; -1 si es de coste de enlace o nula.
int navAreaOf(unsigned char id) {
    if (id == kAreaGround) return kNavAreaGround;
    return id > 0 && id < kNavAreaCount ? static_cast<int>(id) : -1;
}

unsigned short areaFlag(int area) {
    return static_cast<unsigned short>(1u << std::clamp(area, 0, kNavAreaCount - 1));
}

int linkCostSlot(float cost) {
    int best = 0;
    for (int i = 1; i < static_cast<int>(kLinkCosts.size()); ++i) {
        if (std::abs(kLinkCosts[static_cast<std::size_t>(i)] - cost) <
            std::abs(kLinkCosts[static_cast<std::size_t>(best)] - cost)) {
            best = i;
        }
    }
    return best;
}

struct Aabb {
    Vec3 min{kBig, kBig, kBig};
    Vec3 max{-kBig, -kBig, -kBig};

    void add(const Vec3& p) {
        min = Vec3{std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
        max = Vec3{std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
    }
    bool valid() const { return min.x <= max.x && min.y <= max.y && min.z <= max.z; }
    bool overlapsXz(const Aabb& o) const {
        return min.x <= o.max.x && max.x >= o.min.x && min.z <= o.max.z && max.z >= o.min.z;
    }
    bool overlaps(const Aabb& o) const { return overlapsXz(o) && min.y <= o.max.y && max.y >= o.min.y; }
    bool contains(const Vec3& p) const {
        return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y && p.z >= min.z && p.z <= max.z;
    }
    bool containsXz(const Vec3& p) const { return p.x >= min.x && p.x <= max.x && p.z >= min.z && p.z <= max.z; }
};

using TileKey = std::int64_t;
TileKey tileKey(int x, int z) {
    return (static_cast<std::int64_t>(x) << 32) ^ static_cast<std::int64_t>(static_cast<std::uint32_t>(z));
}
int tileX(TileKey key) { return static_cast<int>(key >> 32); }
int tileZ(TileKey key) { return static_cast<int>(static_cast<std::uint32_t>(key & 0xFFFFFFFF)); }

Vec3 transformPoint(const Mat4& m, const Vec3& p) {
    const Vec4 r = m * Vec4{p.x, p.y, p.z, 1.0f};
    return Vec3{r.x, r.y, r.z};
}

// FNV-1a sobre bytes: firmas de cambio.
struct Hasher {
    std::uint64_t value = 1469598103934665603ull;
    void bytes(const void* data, std::size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            value ^= p[i];
            value *= 1099511628211ull;
        }
    }
    template <typename T>
    void add(const T& v) {
        bytes(&v, sizeof(T));
    }
};

std::uint64_t mix64(std::uint64_t x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

// Hash estable (el mismo en cualquier proceso y plataforma): el de las
// entradas de las baldosas horneadas. Los float por sus bits (-0 = 0).
struct StableHash {
    std::uint64_t value = 0x6a09e667f3bcc908ull;
    void u64(std::uint64_t v) { value = mix64(value ^ (v + 0x9e3779b97f4a7c15ull + (value << 6) + (value >> 2))); }
    void i32(int v) { u64(static_cast<std::uint32_t>(v)); }
    void f32(float f) {
        if (f == 0.0f) f = 0.0f;
        std::uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        u64(bits);
    }
    void vec3(const Vec3& v) {
        f32(v.x);
        f32(v.y);
        f32(v.z);
    }
    void text(std::string_view s) {
        u64(s.size());
        std::uint64_t word = 0;
        int count = 0;
        for (const char c : s) {
            word = (word << 8) | static_cast<unsigned char>(c);
            if (++count == 8) {
                u64(word);
                word = 0;
                count = 0;
            }
        }
        u64(word);
    }
};

// Muchos datos (mallas, alturas): palabra a palabra (little endian, como
// todas las plataformas del motor), mas rapido que StableHash.
struct WordHash {
    std::uint64_t h;
    explicit WordHash(std::uint64_t seed) : h(mix64(seed)) {}
    void word(std::uint64_t w) {
        h = (h ^ w) * 0x9e3779b97f4a7c15ull;
        h ^= h >> 31;
    }
    void floats(float a, float b) {
        std::uint32_t x = 0, y = 0;
        std::memcpy(&x, &a, sizeof(x));
        std::memcpy(&y, &b, sizeof(y));
        word(static_cast<std::uint64_t>(x) | (static_cast<std::uint64_t>(y) << 32));
    }
    void bytes(const void* data, std::size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        std::size_t i = 0;
        for (; i + 8 <= size; i += 8) {
            std::uint64_t w = 0;
            std::memcpy(&w, p + i, sizeof(w));
            word(w);
        }
        std::uint64_t tail = 0;
        for (; i < size; ++i) tail = (tail << 8) | p[i];
        word(tail ^ size);
    }
    std::uint64_t value() const { return mix64(h); }
};

// La cadena de transformaciones tal cual (posicion, grados y escala de la
// entidad y de sus padres): lo que guarda la escena, igual en todas las
// plataformas (la matriz de mundo puede variar en el ultimo bit). El
// cuaternion, redondeado, por si alguien lo cambio sin pasar por los grados.
std::uint64_t chainHash(ecs::Entity e) {
    StableHash h;
    for (ecs::Entity p = e; p.valid(); p = p.parent()) {
        const ecs::Transform& t = p.transform();
        h.vec3(t.position);
        h.vec3(t.euler);
        h.vec3(t.scale);
        for (const float q : {t.rotation.x, t.rotation.y, t.rotation.z, t.rotation.w}) {
            h.i32(static_cast<int>(std::lround(q * 512.0f)));
        }
    }
    return h.value;
}

std::uint64_t meshHash(const asset::ModelData& mesh) {
    WordHash w(static_cast<std::uint64_t>(mesh.vertices.size()) * 31u + mesh.indices.size());
    for (const auto& v : mesh.vertices) {
        w.floats(v.position.x, v.position.y);
        w.floats(v.position.z, v.normal.x);
        w.floats(v.normal.y, v.normal.z);
    }
    const std::size_t n = mesh.indices.size();
    for (std::size_t i = 0; i < n; i += 2) {
        const std::uint64_t b = i + 1 < n ? mesh.indices[i + 1] : 0xFFFFFFFFu;
        w.word(static_cast<std::uint64_t>(mesh.indices[i]) | (b << 32));
    }
    return w.value();
}

// La ruta en UTF-8 (string() usaria la pagina de codigos de Windows).
std::string pathText(const std::filesystem::path& p) {
    const std::u8string text = p.u8string();
    return std::string(text.begin(), text.end());
}

std::uint32_t linkUserId(const Uuid& id) {
    const auto v = static_cast<std::uint32_t>(mix64(id.high ^ mix64(id.low)) >> 32);
    return v != 0 ? v : 1u;
}

// Triangulos sueltos (3 vertices por triangulo) en el mundo.
struct TriangleSoup {
    std::vector<float> verts;  // x y z por vertice
    std::vector<int> tris;
    void addTriangle(const Vec3& a, const Vec3& b, const Vec3& c) {
        const int base = static_cast<int>(verts.size() / 3);
        for (const Vec3& p : {a, b, c}) {
            verts.push_back(p.x);
            verts.push_back(p.y);
            verts.push_back(p.z);
        }
        tris.push_back(base);
        tris.push_back(base + 1);
        tris.push_back(base + 2);
    }
    std::size_t triangleCount() const { return tris.size() / 3; }
};

// Fuente de geometria: una entidad con colision estatica.
struct Source {
    enum class Kind { Mesh, Terrain, Plane };
    Kind kind = Kind::Mesh;
    std::uint64_t signature = 0;
    Aabb bounds;
    // Mesh: triangulos en el mundo, repartidos por baldosa (con el borde).
    std::vector<float> verts;
    std::vector<int> tris;
    std::unordered_map<TileKey, std::vector<int>> buckets;
    float bucket_tile = 0.0f;
    float bucket_border = 0.0f;
    // Terrain: snapshot inmutable de las alturas (se toma en el hilo
    // principal al cambiar la fuente; lo leen los hilos de fondo).
    std::shared_ptr<const terrain::TerrainSnapshot> terrain;
    Mat4 world = Mat4::identity();
    float terrain_size = 0.0f;
    float terrain_height = 0.0f;
    // Plane: punto y normal en el mundo.
    Vec3 plane_point{};
    Vec3 plane_normal{0.0f, 1.0f, 0.0f};
    // Cambio pendiente (mallas grandes que se estan arrastrando).
    std::uint64_t pending_signature = 0;
    float pending_time = 0.0f;
    std::uint64_t seen_frame = 0;  // ultima pasada en la que seguia en la escena
    // Horneado: hash estable de lo aplicado (se calcula al aplicar) y el de
    // las alturas del terreno (solo cuando hace falta: es caro).
    std::uint64_t stable = 0;
    std::uint64_t terrain_content = 0;
};

struct Modifier {
    std::uint64_t signature = 0;
    std::uint64_t stable = 0;
    Aabb bounds;
    std::vector<float> footprint;  // poligono convexo en XZ (x, 0, z)...
    unsigned char area_id = RC_NULL_AREA;  // RC_NULL_AREA: bloquea
    bool active = true;  // false: area del proyecto que ya no existe (no hace nada)
};

// Una conexion fuera de malla (un NavMeshLink con ancho da varias).
struct LinkCon {
    Vec3 a{};  // inicio (espacio nav)
    Vec3 b{};  // fin
    bool bidirectional = true;
    unsigned char area_id = kAreaGround;
    unsigned short flags = 1;
    std::uint32_t user = 0;  // id del enlace (dtOffMeshConnection::userId)
};

struct Link {
    std::uint64_t signature = 0;
    std::uint64_t stable = 0;
    Aabb starts;  // caja de los puntos de inicio (sus baldosas guardan el enlace)
    std::vector<LinkCon> cons;
    std::uint32_t user = 0;
    int area = kNavAreaGround;
    std::uint64_t seen_frame = 0;
};

// Un terreno que toca una baldosa: se convierte en triangulos en el hilo de
// fondo (solo lee el snapshot, inmutable).
struct TerrainPiece {
    std::shared_ptr<const terrain::TerrainSnapshot> snapshot;
    Mat4 world = Mat4::identity();
    float size = 0.0f;
    float height = 0.0f;
};

// Triangulos de un terreno dentro de `area` (mundo). `nav_cell` = cell_size de
// la navegacion (muestras mas finas no aportan nada). Pura: vale en cualquier hilo.
void gatherTerrainPiece(const TerrainPiece& piece, const Aabb& area, float nav_cell, TriangleSoup& out) {
    if (!piece.snapshot || !piece.snapshot->heights) return;
    const std::vector<float>& heights = *piece.snapshot->heights;
    const int res = static_cast<int>(piece.snapshot->resolution);
    if (res < 3 || piece.size <= 0.0f ||
        heights.size() < static_cast<std::size_t>(res) * static_cast<std::size_t>(res)) {
        return;
    }
    const float cell = piece.size / static_cast<float>(res - 1);
    const int stride = std::max(1, static_cast<int>(std::floor(nav_cell / cell)));
    // Zona en coordenadas locales del terreno.
    const Mat4 inverse = core::inverse(piece.world);
    Aabb local;
    for (int i = 0; i < 4; ++i) {
        local.add(transformPoint(inverse, Vec3{(i & 1) ? area.max.x : area.min.x, 0.0f, (i & 2) ? area.max.z : area.min.z}));
    }
    const int x0 = std::clamp(static_cast<int>(std::floor(local.min.x / cell)) - stride, 0, res - 1);
    const int x1 = std::clamp(static_cast<int>(std::ceil(local.max.x / cell)) + stride, 0, res - 1);
    const int z0 = std::clamp(static_cast<int>(std::floor(local.min.z / cell)) - stride, 0, res - 1);
    const int z1 = std::clamp(static_cast<int>(std::ceil(local.max.z / cell)) + stride, 0, res - 1);
    // En los vertices de la rejilla la bilineal de TerrainData::sample es la
    // muestra misma: se lee directamente.
    const auto point = [&](int i, int j) {
        i = std::min(i, res - 1);
        j = std::min(j, res - 1);
        const float h = heights[static_cast<std::size_t>(j) * static_cast<std::size_t>(res) + static_cast<std::size_t>(i)] *
                        piece.height;
        return transformPoint(piece.world, Vec3{static_cast<float>(i) * cell, h, static_cast<float>(j) * cell});
    };
    // Agujeros: fuera la celda entera si toca algun vertice agujero (la
    // colision quita los triangulos que los tocan; la navmesh, por si acaso,
    // un poco mas: nunca camina sobre el vacio).
    const std::vector<std::uint8_t>* holes =
        piece.snapshot->hole_count > 0 && piece.snapshot->holes &&
                piece.snapshot->holes->size() >= static_cast<std::size_t>(res) * static_cast<std::size_t>(res)
            ? piece.snapshot->holes.get()
            : nullptr;
    const auto touchesHole = [&](int i, int j) {
        for (int y = j; y <= std::min(j + stride, res - 1); ++y) {
            for (int x = i; x <= std::min(i + stride, res - 1); ++x) {
                if ((*holes)[static_cast<std::size_t>(y) * static_cast<std::size_t>(res) + static_cast<std::size_t>(x)] != 0) {
                    return true;
                }
            }
        }
        return false;
    };
    for (int j = z0; j < z1; j += stride) {
        for (int i = x0; i < x1; i += stride) {
            if (holes != nullptr && touchesHole(i, j)) continue;
            const Vec3 p00 = point(i, j);
            const Vec3 p01 = point(i, j + stride);
            const Vec3 p10 = point(i + stride, j);
            const Vec3 p11 = point(i + stride, j + stride);
            out.addTriangle(p00, p01, p10);
            out.addTriangle(p10, p01, p11);
        }
    }
}

// --- Trabajo de una baldosa (se copia al hilo) --------------------------------

struct TileJob {
    int x = 0;
    int z = 0;
    std::uint64_t version = 0;
    // Epoca de Impl al lanzarse (sube con resetTiles/clear: cambio de escena,
    // reconstruir todo). Un resultado de otra epoca nunca entra en la malla.
    std::uint64_t epoch = 0;
    // Los tipos de agente que hay que generar (los demas salieron del .crnav)
    // y los ajustes de cada uno.
    std::vector<int> layers;
    std::vector<NavigationSettings> settings;
    float terrain_cell = 0.15f;
    float bmin[3]{};
    float bmax[3]{};
    TriangleSoup geometry;
    // Terrenos que tocan la baldosa: sus triangulos se suman a `geometry` en
    // el hilo de fondo (en `terrain_area`, la baldosa con su borde).
    std::vector<TerrainPiece> terrains;
    Aabb terrain_area;
    std::vector<Aabb> volumes;
    std::vector<Modifier> modifiers;  // las areas primero, los que bloquean al final
    std::vector<LinkCon> links;       // los que empiezan en la baldosa (con su borde)
};

struct LayerResult {
    int layer = 0;
    unsigned char* data = nullptr;  // dtAlloc; nullptr = baldosa vacia
    int size = 0;
};

struct TileResult {
    int x = 0;
    int z = 0;
    std::uint64_t version = 0;
    std::uint64_t epoch = 0;  // la del TileJob
    std::vector<LayerResult> layers;
    float milliseconds = 0.0f;
};

void freeResult(TileResult& r) {
    for (LayerResult& l : r.layers) dtFree(l.data);
    r.layers.clear();
}

int borderCells(const NavigationSettings& s) {
    return static_cast<int>(std::ceil(s.agent_radius / s.cell_size)) + 3;
}

// Radio con el que los extremos de un enlace se enganchan a la malla (la malla
// se separa de los bordes un radio de agente).
float linkRadius(const NavigationSettings& s) { return std::max(0.6f, s.agent_radius * 2.0f + s.cell_size); }

// Convex hull 2D (cadena monotona) en XZ.
std::vector<std::pair<float, float>> convexHullXz(std::vector<std::pair<float, float>> points) {
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() < 3) return points;
    const auto cross = [](const std::pair<float, float>& o, const std::pair<float, float>& a,
                          const std::pair<float, float>& b) {
        return (a.first - o.first) * (b.second - o.second) - (a.second - o.second) * (b.first - o.first);
    };
    std::vector<std::pair<float, float>> hull(points.size() * 2);
    std::size_t k = 0;
    for (const auto& p : points) {
        while (k >= 2 && cross(hull[k - 2], hull[k - 1], p) <= 0.0f) --k;
        hull[k++] = p;
    }
    for (std::size_t i = points.size() - 1, t = k + 1; i > 0; --i) {
        const auto& p = points[i - 1];
        while (k >= t && cross(hull[k - 2], hull[k - 1], p) <= 0.0f) --k;
        hull[k++] = p;
    }
    hull.resize(k - 1);
    return hull;
}

// La tuberia de Recast para una baldosa y un tipo de agente (como
// Sample_TileMesh::buildTileMesh). Devuelve los datos de Detour (dtAlloc) o
// nullptr si la baldosa no tiene malla.
LayerResult buildTile(const TileJob& job, const NavigationSettings& s) {
    LayerResult result;
    rcContext ctx(false);
    rcConfig cfg{};
    cfg.cs = s.cell_size;
    cfg.ch = s.cell_height;
    cfg.walkableSlopeAngle = std::clamp(s.max_slope, 0.0f, 89.0f);
    cfg.walkableHeight = std::max(3, static_cast<int>(std::ceil(s.agent_height / cfg.ch)));
    cfg.walkableClimb = std::max(0, static_cast<int>(std::floor(s.max_step_height / cfg.ch)));
    cfg.walkableRadius = std::max(0, static_cast<int>(std::ceil(s.agent_radius / cfg.cs)));
    cfg.maxEdgeLen = static_cast<int>(12.0f / cfg.cs);
    cfg.maxSimplificationError = 1.3f;
    cfg.minRegionArea = static_cast<int>(std::max(0.0f, s.min_region_area) / (cfg.cs * cfg.cs));
    cfg.mergeRegionArea = static_cast<int>(rcSqr(20));
    cfg.maxVertsPerPoly = DT_VERTS_PER_POLYGON;
    cfg.tileSize = s.tile_size;
    cfg.borderSize = borderCells(s);
    cfg.width = cfg.tileSize + cfg.borderSize * 2;
    cfg.height = cfg.tileSize + cfg.borderSize * 2;
    cfg.detailSampleDist = s.detail_sample_distance < 0.9f ? 0.0f : cfg.cs * s.detail_sample_distance;
    cfg.detailSampleMaxError = cfg.ch * s.detail_max_error;
    rcVcopy(cfg.bmin, job.bmin);
    rcVcopy(cfg.bmax, job.bmax);
    cfg.bmin[0] -= static_cast<float>(cfg.borderSize) * cfg.cs;
    cfg.bmin[2] -= static_cast<float>(cfg.borderSize) * cfg.cs;
    cfg.bmax[0] += static_cast<float>(cfg.borderSize) * cfg.cs;
    cfg.bmax[2] += static_cast<float>(cfg.borderSize) * cfg.cs;

    const int ntris = static_cast<int>(job.geometry.triangleCount());
    if (ntris == 0 || job.volumes.empty()) return result;
    const int nverts = static_cast<int>(job.geometry.verts.size() / 3);

    rcHeightfield* solid = rcAllocHeightfield();
    if (solid == nullptr || !rcCreateHeightfield(&ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) {
        rcFreeHeightField(solid);
        return result;
    }
    std::vector<unsigned char> areas(static_cast<std::size_t>(ntris), 0);
    rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, job.geometry.verts.data(), nverts, job.geometry.tris.data(),
                            ntris, areas.data());
    if (!rcRasterizeTriangles(&ctx, job.geometry.verts.data(), nverts, job.geometry.tris.data(), areas.data(), ntris,
                              *solid, cfg.walkableClimb)) {
        rcFreeHeightField(solid);
        return result;
    }
    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid);
    rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid);
    rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *solid);

    rcCompactHeightfield* chf = rcAllocCompactHeightfield();
    const bool compact = chf != nullptr && rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid, *chf);
    rcFreeHeightField(solid);
    if (!compact) {
        rcFreeCompactHeightfield(chf);
        return result;
    }
    if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf)) {
        rcFreeCompactHeightfield(chf);
        return result;
    }

    // Solo dentro de los volumenes (NavMeshBounds).
    for (int cz = 0; cz < chf->height; ++cz) {
        for (int cx = 0; cx < chf->width; ++cx) {
            const rcCompactCell& cell = chf->cells[cx + cz * chf->width];
            const float wx = chf->bmin[0] + (static_cast<float>(cx) + 0.5f) * chf->cs;
            const float wz = chf->bmin[2] + (static_cast<float>(cz) + 0.5f) * chf->cs;
            for (unsigned int i = cell.index, n = cell.index + cell.count; i < n; ++i) {
                if (chf->areas[i] == RC_NULL_AREA) continue;
                const Vec3 p{wx, chf->bmin[1] + static_cast<float>(chf->spans[i].y) * chf->ch, wz};
                bool inside = false;
                for (const Aabb& volume : job.volumes) {
                    if (volume.contains(p)) {
                        inside = true;
                        break;
                    }
                }
                if (!inside) chf->areas[i] = RC_NULL_AREA;
            }
        }
    }
    // Modificadores: primero los de area (Evitar y las del proyecto), despues
    // los que bloquean (ganan). Vienen ya ordenados.
    for (const Modifier& m : job.modifiers) {
        const int n = static_cast<int>(m.footprint.size() / 3);
        if (n < 3) continue;
        rcMarkConvexPolyArea(&ctx, m.footprint.data(), n, m.bounds.min.y, m.bounds.max.y, m.area_id, *chf);
    }

    rcContourSet* cset = rcAllocContourSet();
    rcPolyMesh* pmesh = rcAllocPolyMesh();
    rcPolyMeshDetail* dmesh = rcAllocPolyMeshDetail();
    const auto cleanup = [&]() {
        rcFreeCompactHeightfield(chf);
        rcFreeContourSet(cset);
        rcFreePolyMesh(pmesh);
        rcFreePolyMeshDetail(dmesh);
    };
    bool ok = cset != nullptr && pmesh != nullptr && dmesh != nullptr && rcBuildDistanceField(&ctx, *chf) &&
              rcBuildRegions(&ctx, *chf, cfg.borderSize, cfg.minRegionArea, cfg.mergeRegionArea) &&
              rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset);
    if (!ok || cset->nconts == 0) {
        cleanup();
        return result;
    }
    ok = rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pmesh) &&
         rcBuildPolyMeshDetail(&ctx, *pmesh, *chf, cfg.detailSampleDist, cfg.detailSampleMaxError, *dmesh);
    if (!ok || pmesh->npolys == 0 || pmesh->nverts >= 0xffff) {
        cleanup();
        return result;
    }
    // Banderas: el bit de su area (la mascara de areas de los agentes).
    for (int i = 0; i < pmesh->npolys; ++i) {
        const int area = navAreaOf(pmesh->areas[i]);
        pmesh->flags[i] = area >= 0 ? areaFlag(area) : 0;
    }

    dtNavMeshCreateParams params{};
    params.verts = pmesh->verts;
    params.vertCount = pmesh->nverts;
    params.polys = pmesh->polys;
    params.polyAreas = pmesh->areas;
    params.polyFlags = pmesh->flags;
    params.polyCount = pmesh->npolys;
    params.nvp = pmesh->nvp;
    params.detailMeshes = dmesh->meshes;
    params.detailVerts = dmesh->verts;
    params.detailVertsCount = dmesh->nverts;
    params.detailTris = dmesh->tris;
    params.detailTriCount = dmesh->ntris;
    params.walkableHeight = s.agent_height;
    params.walkableRadius = s.agent_radius;
    params.walkableClimb = s.max_step_height;
    params.tileX = job.x;
    params.tileY = job.z;
    params.tileLayer = 0;
    rcVcopy(params.bmin, pmesh->bmin);
    rcVcopy(params.bmax, pmesh->bmax);
    params.cs = cfg.cs;
    params.ch = cfg.ch;
    params.buildBvTree = true;
    // Enlaces (NavMeshLink): Detour guarda en esta baldosa los que empiezan
    // en ella y los engancha a la malla (y a la de la baldosa de su final al
    // meterlas: el final tiene que caer en esta o en una vecina).
    std::vector<float> con_verts;
    std::vector<float> con_rad;
    std::vector<unsigned short> con_flags;
    std::vector<unsigned char> con_areas;
    std::vector<unsigned char> con_dir;
    std::vector<unsigned int> con_ids;
    if (!job.links.empty()) {
        const float radius = linkRadius(s);
        for (const LinkCon& c : job.links) {
            con_verts.insert(con_verts.end(), {c.a.x, c.a.y, c.a.z, c.b.x, c.b.y, c.b.z});
            con_rad.push_back(radius);
            con_flags.push_back(c.flags);
            con_areas.push_back(c.area_id);
            con_dir.push_back(c.bidirectional ? 1 : 0);
            con_ids.push_back(c.user);
        }
        params.offMeshConVerts = con_verts.data();
        params.offMeshConRad = con_rad.data();
        params.offMeshConFlags = con_flags.data();
        params.offMeshConAreas = con_areas.data();
        params.offMeshConDir = con_dir.data();
        params.offMeshConUserID = con_ids.data();
        params.offMeshConCount = static_cast<int>(job.links.size());
    }
    unsigned char* data = nullptr;
    int size = 0;
    if (dtCreateNavMeshData(&params, &data, &size)) {
        result.data = data;
        result.size = size;
    }
    cleanup();
    return result;
}

// Primitivas convexas: triangulos orientados hacia fuera (Recast decide lo
// transitable por la normal).
void addConvex(TriangleSoup& soup, const std::vector<Vec3>& points, const std::vector<int>& indices,
               const Vec3& center) {
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const Vec3& a = points[static_cast<std::size_t>(indices[i])];
        const Vec3& b = points[static_cast<std::size_t>(indices[i + 1])];
        const Vec3& c = points[static_cast<std::size_t>(indices[i + 2])];
        const Vec3 n = core::cross(b - a, c - a);
        const Vec3 centroid = (a + b + c) * (1.0f / 3.0f);
        if (core::dot(n, centroid - center) < 0.0f) {
            soup.addTriangle(a, c, b);
        } else {
            soup.addTriangle(a, b, c);
        }
    }
}

void boxTriangles(TriangleSoup& soup, const Mat4& world, const Vec3& center, const Vec3& half) {
    std::vector<Vec3> p;
    for (int i = 0; i < 8; ++i) {
        const Vec3 local{center.x + ((i & 1) ? half.x : -half.x), center.y + ((i & 2) ? half.y : -half.y),
                         center.z + ((i & 4) ? half.z : -half.z)};
        p.push_back(transformPoint(world, local));
    }
    static const std::vector<int> kFaces = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                                            2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    addConvex(soup, p, kFaces, transformPoint(world, center));
}

// Capsula (o esfera con half_height = 0) a lo largo de Y y girada a `axis`.
void capsuleTriangles(TriangleSoup& soup, const Mat4& world, const Vec3& center, float radius, float half_height,
                      int axis) {
    constexpr int kRings = 6;     // por semiesfera
    constexpr int kSegments = 12;
    const auto orient = [&](Vec3 p) {
        if (axis == 0) p = Vec3{p.y, -p.x, p.z};
        if (axis == 2) p = Vec3{p.x, -p.z, p.y};
        return transformPoint(world, center + p);
    };
    std::vector<Vec3> points;
    std::vector<int> rows;  // inicio de cada anillo
    // Polo inferior, anillos, polo superior.
    points.push_back(orient(Vec3{0.0f, -half_height - radius, 0.0f}));
    for (int ring = 1; ring < kRings * 2; ++ring) {
        const float t = static_cast<float>(ring) / static_cast<float>(kRings * 2) * core::kPi;  // 0..pi
        const float y = -std::cos(t) * radius + (t < core::kPi * 0.5f ? -half_height : half_height);
        const float r = std::sin(t) * radius;
        rows.push_back(static_cast<int>(points.size()));
        for (int s = 0; s < kSegments; ++s) {
            const float a = static_cast<float>(s) / kSegments * 2.0f * core::kPi;
            points.push_back(orient(Vec3{std::cos(a) * r, y, std::sin(a) * r}));
        }
        // Ecuador: el tramo recto de la capsula (otro anillo a la misma r).
        if (ring == kRings && half_height > 0.0f) {
            rows.push_back(static_cast<int>(points.size()));
            for (int s = 0; s < kSegments; ++s) {
                const float a = static_cast<float>(s) / kSegments * 2.0f * core::kPi;
                points.push_back(orient(Vec3{std::cos(a) * radius, half_height, std::sin(a) * radius}));
            }
        }
    }
    const int top = static_cast<int>(points.size());
    points.push_back(orient(Vec3{0.0f, half_height + radius, 0.0f}));
    std::vector<int> idx;
    for (int s = 0; s < kSegments; ++s) {
        const int n = (s + 1) % kSegments;
        idx.insert(idx.end(), {0, rows.front() + s, rows.front() + n});
        idx.insert(idx.end(), {top, rows.back() + n, rows.back() + s});
    }
    for (std::size_t r = 0; r + 1 < rows.size(); ++r) {
        for (int s = 0; s < kSegments; ++s) {
            const int n = (s + 1) % kSegments;
            const int a = rows[r] + s, b = rows[r] + n, c = rows[r + 1] + s, d = rows[r + 1] + n;
            idx.insert(idx.end(), {a, c, d, a, d, b});
        }
    }
    addConvex(soup, points, idx, transformPoint(world, center));
}

float frand() {
    static thread_local std::mt19937 rng{std::random_device{}()};
    return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng);
}

// El enlace fuera de malla esta enganchado por los dos lados (inicio y final).
bool offMeshConnected(const dtMeshTile* tile, const dtPoly& poly) {
    bool start = false, end = false;
    for (unsigned int l = poly.firstLink; l != DT_NULL_LINK; l = tile->links[l].next) {
        if (tile->links[l].edge == 0) start = true;
        if (tile->links[l].edge == 1) end = true;
    }
    return start && end;
}

// Los datos de una baldosa como los dejo dtCreateNavMeshData: al meterla,
// Detour escribe en ellos (los enlaces entre poligonos y los extremos de los
// NavMeshLink enganchados a la malla) y addTile lo rehace todo al cargarla.
// Asi el .crnav no depende de las baldosas vecinas y se comprime mejor.
void pristineTileData(std::vector<std::uint8_t>& bytes) {
    if (bytes.size() < sizeof(dtMeshHeader)) return;
    dtMeshHeader header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    const std::size_t header_size = static_cast<std::size_t>(dtAlign4(static_cast<int>(sizeof(dtMeshHeader))));
    const std::size_t verts_size = static_cast<std::size_t>(dtAlign4(static_cast<int>(sizeof(float)) * 3 * header.vertCount));
    const std::size_t polys_size = static_cast<std::size_t>(dtAlign4(static_cast<int>(sizeof(dtPoly)) * header.polyCount));
    const std::size_t links_size = static_cast<std::size_t>(dtAlign4(static_cast<int>(sizeof(dtLink)) * header.maxLinkCount));
    const std::size_t detail_meshes_size =
        static_cast<std::size_t>(dtAlign4(static_cast<int>(sizeof(dtPolyDetail)) * header.detailMeshCount));
    const std::size_t detail_verts_size =
        static_cast<std::size_t>(dtAlign4(static_cast<int>(sizeof(float)) * 3 * header.detailVertCount));
    const std::size_t detail_tris_size = static_cast<std::size_t>(dtAlign4(4 * header.detailTriCount));
    const std::size_t bv_size = static_cast<std::size_t>(dtAlign4(static_cast<int>(sizeof(dtBVNode)) * header.bvNodeCount));
    const std::size_t cons_size =
        static_cast<std::size_t>(dtAlign4(static_cast<int>(sizeof(dtOffMeshConnection)) * header.offMeshConCount));
    const std::size_t polys_at = header_size + verts_size;
    const std::size_t links_at = polys_at + polys_size;
    const std::size_t cons_at = links_at + links_size + detail_meshes_size + detail_verts_size + detail_tris_size + bv_size;
    if (cons_at + cons_size > bytes.size()) return;
    std::memset(bytes.data() + links_at, 0, links_size);
    for (int i = 0; i < header.polyCount; ++i) {
        dtPoly poly;
        std::memcpy(&poly, bytes.data() + polys_at + static_cast<std::size_t>(i) * sizeof(dtPoly), sizeof(dtPoly));
        poly.firstLink = 0;
        std::memcpy(bytes.data() + polys_at + static_cast<std::size_t>(i) * sizeof(dtPoly), &poly, sizeof(dtPoly));
    }
    for (int i = 0; i < header.offMeshConCount; ++i) {
        dtOffMeshConnection con;
        std::memcpy(&con, bytes.data() + cons_at + static_cast<std::size_t>(i) * sizeof(dtOffMeshConnection), sizeof(con));
        if (con.poly >= header.polyCount) continue;
        dtPoly poly;
        std::memcpy(&poly, bytes.data() + polys_at + static_cast<std::size_t>(con.poly) * sizeof(dtPoly), sizeof(dtPoly));
        for (int k = 0; k < 2; ++k) {
            if (poly.verts[k] >= header.vertCount) continue;
            std::memcpy(bytes.data() + header_size + static_cast<std::size_t>(poly.verts[k]) * 3 * sizeof(float),
                        &con.pos[k * 3], 3 * sizeof(float));
        }
    }
}

bool sameAreas(const std::vector<NavAreaOverride>& a, const std::vector<NavAreaOverride>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].area != b[i].area || a[i].walkable != b[i].walkable || a[i].cost != b[i].cost) return false;
    }
    return true;
}

}  // namespace

// ================================================================================

struct NavigationSystem::Impl {
    NavigationSettings settings;

    // Origen flotante: la malla vive en su propio espacio ("nav") y no se
    // rehace cuando el mundo se desplaza. nav = local + nav_offset (la suma
    // de los desplazamientos). Se convierte al entrar y al salir: posiciones
    // de las entidades, destinos y resultados de las consultas.
    Vec3 nav_offset{};
    Vec3 toNav(const Vec3& p) const { return p + nav_offset; }
    Vec3 fromNav(const Vec3& p) const { return p - nav_offset; }
    Mat4 navWorld(ecs::Entity e) const {
        Mat4 m = e.worldMatrix();
        m.m[3][0] += nav_offset.x;
        m.m[3][1] += nav_offset.y;
        m.m[3][2] += nav_offset.z;
        return m;
    }
    // Nada guardado en espacio nav (recien vaciada con clear): nav_offset se
    // puede cambiar sin mover nada.
    bool navSpaceEmpty() const {
        if (!volumes.empty() || !active_tiles.empty() || !tiles.empty() || !sources.empty() || !modifiers.empty() ||
            !links.empty() || !agents.empty()) {
            return false;
        }
        for (const auto& layer : layers) {
            if (!layer->tiles.empty() || !layer->parked.empty()) return false;
        }
        return true;
    }
    MeshProvider mesh_provider;
    TerrainProvider terrain_provider;
    physics::PhysicsSystem* physics = nullptr;
    float time = 0.0f;

    // --- Tipos de agente: una malla, consulta y multitud por tipo ---
    struct LayerTile {
        bool has_data = false;  // en la malla
        bool built = false;     // generada (o cargada) con la version de ahora
        bool baked = false;     // salio del .crnav
        int polygons = 0;
        std::size_t bytes = 0;
        // Para dibujar (se rehace al meter la baldosa).
        std::vector<Vec3> triangles;
        std::vector<std::uint8_t> areas;
        std::vector<Vec3> edges;
        std::vector<Vec3> links;
    };
    // Filtros 1..15 de una multitud: agentes con costes o mascara propios
    // (los que coinciden comparten hueco).
    struct FilterSlot {
        std::uint64_t signature = 0;
        std::uint32_t mask = kNavAllAreas;
        std::array<float, kNavAreaCount> costs{};
        int users = 0;
    };
    // Un agente quitado mientras DetourCrowd lo llevaba por un enlace: su hueco
    // se aparca hasta que acaba esa animacion (si no, la heredaria el
    // siguiente agente que entrara en ese hueco).
    struct Parked {
        int index = -1;
        float seconds = 0.0f;
    };
    struct Layer {
        NavigationSettings settings;  // los del proyecto con el agente de este tipo
        std::string name;
        std::uint64_t key = 0;  // hash del nombre (el .crnav)
        dtNavMesh* navmesh = nullptr;
        dtNavMeshQuery* query = nullptr;
        dtCrowd* crowd = nullptr;
        dtQueryFilter filter;  // costes del proyecto, todas las areas
        std::unordered_map<TileKey, LayerTile> tiles;
        NavDebugMesh debug;
        bool debug_dirty = true;
        std::vector<FilterSlot> slots;
        std::vector<Parked> parked;
    };
    std::vector<std::unique_ptr<Layer>> layers;  // 0 = el principal
    int max_tiles = 0;
    std::array<float, kNavAreaCount> runtime_costs{};  // >= 0: puesto con setAreaCost
    std::uint64_t debug_counter = 0;

    // --- Escena observada (por UUID: al volver de Play el mundo se
    // reconstruye con otros handles y la malla no tiene por que rehacerse) ---
    std::unordered_map<Uuid, Source> sources;
    std::unordered_map<Uuid, Modifier> modifiers;
    std::unordered_map<Uuid, Link> links;
    std::unordered_map<std::uint32_t, Uuid> link_ids;  // dtOffMeshConnection::userId -> enlace
    std::vector<Aabb> volumes;
    std::vector<std::uint64_t> volume_hashes;  // estables, uno por volumen
    std::uint64_t volumes_signature = 0;
    std::unordered_set<TileKey> active_tiles;  // dentro de algun volumen
    std::vector<entt::entity> candidates;      // reutilizado cada frame
    std::uint64_t scan_frame = 0;
    std::uint64_t link_frame = 0;
    bool dirty_all = false;

    // --- Baldosas (comunes a todos los tipos) ---
    struct TileState {
        std::uint64_t version = 0;  // sube al ensuciarse
        bool in_flight = false;
    };
    std::unordered_map<TileKey, TileState> tiles;
    std::deque<TileKey> dirty_queue;
    std::unordered_set<TileKey> dirty_set;
    float last_tile_ms = 0.0f;
    std::uint64_t built_once = 0;  // baldosas terminadas desde el ultimo clear

    // --- Hilos ---
    std::vector<std::thread> workers;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::unique_ptr<TileJob>> jobs;
    std::vector<TileResult> results;
    bool quit = false;
    int in_flight = 0;
    // Sube con resetTiles (y clear): los trabajos que aun corren en los hilos
    // vuelven con la vieja y se tiran sin tocar las baldosas nuevas (antes
    // una baldosa de la escena anterior con la misma version entraba en la
    // malla de la nueva).
    std::uint64_t epoch = 1;
    // World::sceneGeneration de lo que hay en la malla (0 = aun nada).
    std::uint64_t scene_generation = 0;

    // --- Malla horneada leida (.crnav): por tipo (su clave) y baldosa, las
    // variantes guardadas (cada una con el hash de sus entradas) ---
    std::unordered_map<std::uint64_t, std::unordered_map<TileKey, std::vector<NavBakeTile>>> baked;
    NavBakeStatus bake_status;

    // --- Agentes ---
    // Cruce de un enlace: de donde estaba al inicio del enlace y de ahi al final.
    struct LinkMove {
        bool active = false;
        bool crowd_anim = false;  // DetourCrowd tambien lo anima (lo subio el; se espera a que acabe)
        float t = 0.0f;
        float approach = 0.0f;  // segundos hasta el inicio del enlace
        float duration = 0.0f;  // total
        Vec3 init{};
        Vec3 start{};
        Vec3 end{};
        std::uint32_t user = 0;
        int area = kNavAreaGround;
    };
    struct Agent {
        int layer = 0;
        int index = -1;
        int slot = 0;  // filtro de la multitud
        bool has_target = false;
        Vec3 target{};
        bool target_sent = false;
        Vec3 written{};  // posicion que se escribio (para ver si la movieron desde fuera)
        bool written_valid = false;
        NavAgent params{};
        LinkMove move;
        Vec3 pre{};  // posicion antes de DetourCrowd::update
    };
    std::unordered_map<entt::entity, Agent> agents;
    std::vector<NavLinkEvent> link_events;
    mutable std::unordered_set<std::string> warned;
    ecs::World* world = nullptr;

    Impl() {
        runtime_costs.fill(-1.0f);
        ensureLayers();
        startWorkers();
    }
    ~Impl() {
        stopWorkers();
        freeMesh();
    }

    void warnOnce(const std::string& text) const {
        if (warned.insert(text).second) std::cerr << "[Navegacion] " << text << "\n";
    }

    Layer* layerPtr(int i) const {
        return i >= 0 && i < static_cast<int>(layers.size()) ? layers[static_cast<std::size_t>(i)].get() : nullptr;
    }

    // ---------------------------------------------------------------- hilos
    void startWorkers() {
        const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
        const int count = settings.build_threads > 0 ? settings.build_threads
                                                     : static_cast<int>(std::clamp(hw / 2u, 1u, 6u));
        quit = false;
        for (int i = 0; i < count; ++i) {
            workers.emplace_back([this]() {
                for (;;) {
                    std::unique_ptr<TileJob> job;
                    {
                        std::unique_lock lock(mutex);
                        wake.wait(lock, [this]() { return quit || !jobs.empty(); });
                        if (quit) return;
                        job = std::move(jobs.front());
                        jobs.pop_front();
                    }
                    const auto start = std::chrono::steady_clock::now();
                    for (const TerrainPiece& piece : job->terrains) {
                        gatherTerrainPiece(piece, job->terrain_area, job->terrain_cell, job->geometry);
                    }
                    job->terrains.clear();  // suelta los snapshots
                    TileResult r;
                    r.x = job->x;
                    r.z = job->z;
                    r.version = job->version;
                    r.epoch = job->epoch;
                    for (std::size_t i = 0; i < job->layers.size(); ++i) {
                        LayerResult layer = buildTile(*job, job->settings[i]);
                        layer.layer = job->layers[i];
                        r.layers.push_back(layer);
                    }
                    r.milliseconds =
                        std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
                    std::lock_guard lock(mutex);
                    results.push_back(std::move(r));
                }
            });
        }
    }

    void stopWorkers() {
        {
            std::lock_guard lock(mutex);
            quit = true;
            jobs.clear();
        }
        wake.notify_all();
        for (std::thread& t : workers) t.join();
        workers.clear();
        for (TileResult& r : results) freeResult(r);
        results.clear();
        in_flight = 0;
    }

    // ---------------------------------------------------------------- capas
    // Una capa por tipo de agente (con los ajustes de ahora).
    void ensureLayers() {
        const int count = std::clamp(settings.agentTypeCount(), 1, kMaxAgentTypes);
        while (static_cast<int>(layers.size()) > count) {
            freeLayerMesh(static_cast<int>(layers.size()) - 1);
            layers.pop_back();
        }
        while (static_cast<int>(layers.size()) < count) layers.push_back(std::make_unique<Layer>());
        for (int i = 0; i < count; ++i) {
            Layer& L = *layers[static_cast<std::size_t>(i)];
            L.settings = settings.forAgentType(i);
            L.name = settings.agentType(i).name;
            StableHash h;
            h.text(L.name);
            L.key = h.value;
        }
    }

    int maxBorderCells() const {
        int border = 0;
        for (const auto& L : layers) border = std::max(border, borderCells(L->settings));
        return layers.empty() ? borderCells(settings) : border;
    }
    float maxBorder() const { return static_cast<float>(maxBorderCells()) * settings.cell_size; }

    // ---------------------------------------------------------------- malla
    void freeLayerMesh(int i) {
        Layer& L = *layers[static_cast<std::size_t>(i)];
        for (auto& [handle, agent] : agents) {
            if (agent.layer != i) continue;
            if (agent.move.active) {
                pushLinkEvent(false, handle, agent.move);
                agent.move = LinkMove{};
            }
            agent.index = -1;
            agent.slot = 0;
            agent.target_sent = false;
        }
        if (L.crowd != nullptr) dtFreeCrowd(L.crowd);
        L.crowd = nullptr;
        L.slots.clear();
        L.parked.clear();
        if (L.query != nullptr) dtFreeNavMeshQuery(L.query);
        L.query = nullptr;
        if (L.navmesh != nullptr) dtFreeNavMesh(L.navmesh);
        L.navmesh = nullptr;
        L.tiles.clear();
        L.debug_dirty = true;
    }

    void freeMesh() {
        for (int i = 0; i < static_cast<int>(layers.size()); ++i) freeLayerMesh(i);
        max_tiles = 0;
    }

    // dtNavMesh con sitio para `needed` baldosas (y la consulta y la multitud), por tipo.
    void createMesh(int needed) {
        freeMesh();
        int capacity = 1024;
        while (capacity < needed * 2) capacity *= 2;
        for (auto& layer : layers) {
            Layer& L = *layer;
            L.navmesh = dtAllocNavMesh();
            dtNavMeshParams params{};
            params.orig[0] = params.orig[1] = params.orig[2] = 0.0f;
            params.tileWidth = settings.tileWorldSize();
            params.tileHeight = settings.tileWorldSize();
            params.maxTiles = capacity;
            params.maxPolys = 1 << 16;
            if (dtStatusFailed(L.navmesh->init(&params))) {
                std::cerr << "[Navegacion] No se pudo crear la malla\n";
                dtFreeNavMesh(L.navmesh);
                L.navmesh = nullptr;
                continue;
            }
            L.query = dtAllocNavMeshQuery();
            L.query->init(L.navmesh, 4096);
            L.crowd = dtAllocCrowd();
            L.crowd->init(std::max(1, settings.max_agents), 4.0f, L.navmesh);
        }
        if (layers.empty() || layers[0]->navmesh == nullptr) {
            freeMesh();
            return;
        }
        max_tiles = capacity;
        applyCosts();
    }

    // Multitudes nuevas (salir de Play): sin agentes ni animaciones de enlace a medias.
    void resetCrowds() {
        for (auto& layer : layers) {
            Layer& L = *layer;
            if (L.crowd == nullptr || L.navmesh == nullptr) continue;
            dtFreeCrowd(L.crowd);
            L.crowd = dtAllocCrowd();
            L.crowd->init(std::max(1, settings.max_agents), 4.0f, L.navmesh);
            L.slots.clear();
            L.parked.clear();
        }
        applyCosts();
    }

    float baseCost(int area) const {
        const float runtime = runtime_costs[static_cast<std::size_t>(area)];
        return runtime >= 0.0f ? runtime : settings.areaCost(area);
    }

    void configureFilter(dtQueryFilter& f, std::uint32_t mask, const std::array<float, kNavAreaCount>* costs) const {
        f.setIncludeFlags(static_cast<unsigned short>(mask & kNavAllAreas));
        f.setExcludeFlags(0);
        for (int i = 0; i < kNavAreaCount; ++i) {
            const float own = costs != nullptr ? (*costs)[static_cast<std::size_t>(i)] : -1.0f;
            f.setAreaCost(recastArea(i), std::max(own >= 0.0f ? own : baseCost(i), 0.0f));
        }
        for (std::size_t j = 0; j < kLinkCosts.size(); ++j) {
            f.setAreaCost(static_cast<int>(kFirstLinkCostArea) + static_cast<int>(j), kLinkCosts[j]);
        }
    }

    void applyCosts() {
        for (auto& layer : layers) {
            Layer& L = *layer;
            configureFilter(L.filter, kNavAllAreas, nullptr);
            if (L.crowd == nullptr) continue;
            configureFilter(*L.crowd->getEditableFilter(0), kNavAllAreas, nullptr);
            for (std::size_t k = 0; k < L.slots.size(); ++k) {
                configureFilter(*L.crowd->getEditableFilter(static_cast<int>(k) + 1), L.slots[k].mask, &L.slots[k].costs);
            }
        }
    }

    // Todo desde cero (cambio de ajustes, rebuildAll).
    void resetTiles() {
        {
            std::lock_guard lock(mutex);
            // Los trabajos en cola y los resultados sin recoger contaban en
            // `in_flight`: se descuentan (antes se perdian y, tras unos
            // cuantos cambios de escena a medio construir, dispatch() no
            // lanzaba nada mas: la malla dejaba de construirse para siempre).
            in_flight -= static_cast<int>(jobs.size() + results.size());
            jobs.clear();
            for (TileResult& r : results) freeResult(r);
            results.clear();
            ++epoch;  // los que siguen en los hilos vuelven con la epoca vieja
        }
        in_flight = std::max(in_flight, 0);
        // Las que estan en los hilos volveran con una version y una epoca
        // viejas (se tiran en collect sin tocar la baldosa).
        for (auto& [key, tile] : tiles) {
            tile.in_flight = false;
            ++tile.version;
        }
        for (auto& layer : layers) {
            Layer& L = *layer;
            L.tiles.clear();
            if (L.navmesh != nullptr) {
                for (int i = 0; i < L.navmesh->getMaxTiles(); ++i) {
                    const dtMeshTile* t = static_cast<const dtNavMesh*>(L.navmesh)->getTile(i);
                    if (t != nullptr && t->header != nullptr) L.navmesh->removeTile(L.navmesh->getTileRef(t), nullptr, nullptr);
                }
            }
            L.debug_dirty = true;
        }
        dirty_all = true;
    }

    // ---------------------------------------------------------------- fuentes
    static bool excluded(ecs::Entity e) {
        if (!e.activeInHierarchy()) return true;
        if (const physics::Rigidbody* rb = e.tryGet<physics::Rigidbody>(); rb != nullptr && rb->type == physics::BodyType::Dynamic) {
            return true;
        }
        for (ecs::Entity p = e; p.valid(); p = p.parent()) {
            if (p.has<NavAgent>()) return true;  // los agentes no se tallan a si mismos
        }
        return false;
    }

    // Firma de la geometria de colision de la entidad (0 = no aporta nada).
    std::uint64_t signatureOf(ecs::Entity e, const asset::ModelData*& mesh,
                              std::shared_ptr<const terrain::TerrainData>& terrain_data) {
        Hasher h;
        bool any = false;
        const Mat4 world = navWorld(e);
        h.add(world);
        if (const auto* c = e.tryGet<physics::BoxCollider>(); c && !c->material.is_trigger) {
            h.add(1);
            h.add(c->size);
            h.add(c->center);
            any = true;
        }
        if (const auto* c = e.tryGet<physics::SphereCollider>(); c && !c->material.is_trigger) {
            h.add(2);
            h.add(c->radius);
            h.add(c->center);
            any = true;
        }
        if (const auto* c = e.tryGet<physics::CapsuleCollider>(); c && !c->material.is_trigger) {
            h.add(3);
            h.add(c->radius);
            h.add(c->height);
            h.add(c->axis);
            h.add(c->center);
            any = true;
        }
        if (const auto* c = e.tryGet<physics::MeshCollider>(); c && !c->material.is_trigger && mesh_provider) {
            mesh = mesh_provider(e);
            if (mesh != nullptr) {
                h.add(4);
                h.add(mesh);
                h.add(mesh->vertices.size());
                h.add(mesh->indices.size());
                any = true;
            }
        }
        if (const auto* c = e.tryGet<physics::PlaneCollider>(); c && !c->material.is_trigger) {
            h.add(5);
            any = true;
        }
        if (const auto* t = e.tryGet<terrain::Terrain>(); t && t->collision && terrain_provider) {
            terrain_data = terrain_provider(e);
            if (terrain_data && terrain_data->resolution() >= 3) {
                h.add(6);
                h.add(terrain_data.get());
                h.add(terrain_data->collisionVersion());
                h.add(t->size);
                h.add(t->height);
                any = true;
            }
        }
        return any ? (h.value | 1u) : 0;
    }

    void buildSource(ecs::Entity e, Source& src, const asset::ModelData* mesh,
                     const std::shared_ptr<const terrain::TerrainData>& terrain_data) {
        const Mat4 world = navWorld(e);
        src.verts.clear();
        src.tris.clear();
        src.buckets.clear();
        src.bucket_tile = 0.0f;
        src.bounds = Aabb{};
        src.terrain.reset();
        src.world = world;
        // Lo que se aplica, en estable (horneado): la cadena de
        // transformaciones y los datos de los colliders tal cual.
        StableHash stable;
        stable.u64(chainHash(e));
        src.terrain_content = 0;

        if (terrain_data) {
            const terrain::Terrain& t = e.get<terrain::Terrain>();
            src.kind = Source::Kind::Terrain;
            src.terrain = terrain_data->snapshot();  // hilo principal
            src.terrain_size = t.size;
            src.terrain_height = t.height;
            for (int i = 0; i < 8; ++i) {
                src.bounds.add(transformPoint(world, Vec3{(i & 1) ? t.size : 0.0f, (i & 2) ? t.height : 0.0f,
                                                          (i & 4) ? t.size : 0.0f}));
            }
            stable.u64(6);
            stable.f32(t.size);
            stable.f32(t.height);
            stable.u64(terrain_data->resolution());
            // Un terreno con otros colliders en la misma entidad: se suman como malla.
        }
        if (e.has<physics::PlaneCollider>() && !e.get<physics::PlaneCollider>().material.is_trigger) {
            src.kind = Source::Kind::Plane;
            src.plane_point = transformPoint(world, Vec3{});
            const Vec3 n = transformPoint(world, Vec3{0.0f, 1.0f, 0.0f}) - src.plane_point;
            src.plane_normal = core::length(n) > 1e-6f ? core::normalize(n) : Vec3{0.0f, 1.0f, 0.0f};
            src.bounds.add(Vec3{-kBig, -kBig, -kBig});
            src.bounds.add(Vec3{kBig, kBig, kBig});
            stable.u64(5);
        }

        TriangleSoup soup;
        if (const auto* c = e.tryGet<physics::BoxCollider>(); c && !c->material.is_trigger) {
            boxTriangles(soup, world, c->center,
                         Vec3{std::abs(c->size.x) * 0.5f, std::abs(c->size.y) * 0.5f, std::abs(c->size.z) * 0.5f});
            stable.u64(1);
            stable.vec3(c->size);
            stable.vec3(c->center);
        }
        if (const auto* c = e.tryGet<physics::SphereCollider>(); c && !c->material.is_trigger) {
            capsuleTriangles(soup, world, c->center, std::max(c->radius, 1e-3f), 0.0f, 1);
            stable.u64(2);
            stable.f32(c->radius);
            stable.vec3(c->center);
        }
        if (const auto* c = e.tryGet<physics::CapsuleCollider>(); c && !c->material.is_trigger) {
            const float radius = std::max(c->radius, 1e-3f);
            capsuleTriangles(soup, world, c->center, radius, std::max(c->height * 0.5f - radius, 0.0f),
                             static_cast<int>(c->axis));
            stable.u64(3);
            stable.f32(c->radius);
            stable.f32(c->height);
            stable.i32(static_cast<int>(c->axis));
            stable.vec3(c->center);
        }
        if (mesh != nullptr) {
            const auto& v = mesh->vertices;
            const auto& idx = mesh->indices;
            for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
                if (idx[i] >= v.size() || idx[i + 1] >= v.size() || idx[i + 2] >= v.size()) continue;
                const Vec3 a = transformPoint(world, v[idx[i]].position);
                const Vec3 b = transformPoint(world, v[idx[i + 1]].position);
                const Vec3 c = transformPoint(world, v[idx[i + 2]].position);
                // Orientacion por las normales de la malla (el orden de los
                // vertices cambia entre formatos y con escalas negativas).
                const Vec3 ln = v[idx[i]].normal + v[idx[i + 1]].normal + v[idx[i + 2]].normal;
                const Vec3 wn = transformPoint(world, ln) - transformPoint(world, Vec3{});
                if (core::dot(core::cross(b - a, c - a), wn) < 0.0f) {
                    soup.addTriangle(a, c, b);
                } else {
                    soup.addTriangle(a, b, c);
                }
            }
            stable.u64(4);
            stable.u64(meshHash(*mesh));
        }
        if (!soup.tris.empty()) {
            if (src.kind != Source::Kind::Terrain && src.kind != Source::Kind::Plane) src.kind = Source::Kind::Mesh;
            src.verts = std::move(soup.verts);
            src.tris = std::move(soup.tris);
            for (std::size_t i = 0; i < src.verts.size(); i += 3) {
                src.bounds.add(Vec3{src.verts[i], src.verts[i + 1], src.verts[i + 2]});
            }
        } else if (!terrain_data && src.kind != Source::Kind::Plane) {
            src.kind = Source::Kind::Mesh;
        }
        src.stable = stable.value;
    }

    // Hash estable de lo que aporta la fuente (las alturas del terreno, solo
    // la primera vez que hace falta).
    std::uint64_t sourceHash(Source& src) {
        if (src.kind == Source::Kind::Terrain && src.terrain && src.terrain_content == 0) {
            WordHash w(src.terrain->resolution);
            if (src.terrain->heights) {
                w.bytes(src.terrain->heights->data(), src.terrain->heights->size() * sizeof(float));
            }
            // Si el snapshot gana mas datos que cambian la malla (agujeros...),
            // tienen que sumarse aqui o un .crnav viejo se seguiria usando.
            src.terrain_content = w.value() | 1u;
        }
        return mix64(src.stable ^ src.terrain_content);
    }

    // Triangulos de la fuente por baldosa (con el borde de la baldosa).
    void ensureBuckets(Source& src) {
        const float tile = settings.tileWorldSize();
        const float border = maxBorder();
        if (src.bucket_tile == tile && src.bucket_border == border) return;
        src.buckets.clear();
        src.bucket_tile = tile;
        src.bucket_border = border;
        for (std::size_t t = 0; t + 2 < src.tris.size(); t += 3) {
            float lo_x = kBig, lo_z = kBig, hi_x = -kBig, hi_z = -kBig;
            for (int k = 0; k < 3; ++k) {
                const std::size_t v = static_cast<std::size_t>(src.tris[t + static_cast<std::size_t>(k)]) * 3;
                lo_x = std::min(lo_x, src.verts[v]);
                hi_x = std::max(hi_x, src.verts[v]);
                lo_z = std::min(lo_z, src.verts[v + 2]);
                hi_z = std::max(hi_z, src.verts[v + 2]);
            }
            const int x0 = static_cast<int>(std::floor((lo_x - border) / tile));
            const int x1 = static_cast<int>(std::floor((hi_x + border) / tile));
            const int z0 = static_cast<int>(std::floor((lo_z - border) / tile));
            const int z1 = static_cast<int>(std::floor((hi_z + border) / tile));
            for (int z = z0; z <= z1; ++z) {
                for (int x = x0; x <= x1; ++x) {
                    if (!active_tiles.contains(tileKey(x, z))) continue;
                    src.buckets[tileKey(x, z)].push_back(static_cast<int>(t / 3));
                }
            }
        }
    }

    // Geometria de una baldosa (area con borde en [lo, hi] del mundo). Con
    // `terrains`, los terrenos no se triangulan aqui: se apuntan para el hilo.
    void gather(TileKey key, const Aabb& area, TriangleSoup& out, std::vector<TerrainPiece>* terrains = nullptr) {
        for (auto& [handle, src] : sources) {
            if (!src.bounds.overlapsXz(area)) continue;
            // Triangulos (primitivas y mallas).
            if (!src.tris.empty()) {
                ensureBuckets(src);
                const auto it = src.buckets.find(key);
                if (it != src.buckets.end()) {
                    for (const int t : it->second) {
                        const std::size_t base = static_cast<std::size_t>(t) * 3;
                        Vec3 p[3];
                        for (int k = 0; k < 3; ++k) {
                            const std::size_t v = static_cast<std::size_t>(src.tris[base + static_cast<std::size_t>(k)]) * 3;
                            p[k] = Vec3{src.verts[v], src.verts[v + 1], src.verts[v + 2]};
                        }
                        out.addTriangle(p[0], p[1], p[2]);
                    }
                }
            }
            if (src.kind == Source::Kind::Terrain && src.terrain) {
                TerrainPiece piece{src.terrain, src.world, src.terrain_size, src.terrain_height};
                if (terrains != nullptr) {
                    terrains->push_back(std::move(piece));
                } else {
                    gatherTerrainPiece(piece, area, settings.cell_size, out);
                }
            } else if (src.kind == Source::Kind::Plane) {
                const Vec3& n = src.plane_normal;
                if (std::abs(n.y) < 0.2f) continue;  // plano casi vertical: nada transitable
                const auto y = [&](float x, float z) {
                    return src.plane_point.y - (n.x * (x - src.plane_point.x) + n.z * (z - src.plane_point.z)) / n.y;
                };
                const Vec3 c00{area.min.x, y(area.min.x, area.min.z), area.min.z};
                const Vec3 c01{area.min.x, y(area.min.x, area.max.z), area.max.z};
                const Vec3 c10{area.max.x, y(area.max.x, area.min.z), area.min.z};
                const Vec3 c11{area.max.x, y(area.max.x, area.max.z), area.max.z};
                if (n.y > 0.0f) {
                    out.addTriangle(c00, c01, c10);
                    out.addTriangle(c10, c01, c11);
                } else {
                    out.addTriangle(c00, c10, c01);
                    out.addTriangle(c10, c11, c01);
                }
            }
        }
    }

    // ---------------------------------------------------------------- cambios
    void markArea(const Aabb& box) {
        if (!box.valid()) return;
        const float tile = settings.tileWorldSize();
        const float border = maxBorder();
        // Planos infinitos: todas las baldosas activas.
        if (box.max.x - box.min.x > kBig || box.max.z - box.min.z > kBig) {
            for (const TileKey key : active_tiles) markTile(key);
            return;
        }
        const int x0 = static_cast<int>(std::floor((box.min.x - border) / tile));
        const int x1 = static_cast<int>(std::floor((box.max.x + border) / tile));
        const int z0 = static_cast<int>(std::floor((box.min.z - border) / tile));
        const int z1 = static_cast<int>(std::floor((box.max.z + border) / tile));
        if (static_cast<std::int64_t>(x1 - x0 + 1) * (z1 - z0 + 1) > static_cast<std::int64_t>(active_tiles.size())) {
            for (const TileKey key : active_tiles) {
                const int x = tileX(key), z = tileZ(key);
                if (x >= x0 && x <= x1 && z >= z0 && z <= z1) markTile(key);
            }
            return;
        }
        for (int z = z0; z <= z1; ++z) {
            for (int x = x0; x <= x1; ++x) {
                if (active_tiles.contains(tileKey(x, z))) markTile(tileKey(x, z));
            }
        }
    }

    void markTile(TileKey key) {
        TileState& tile = tiles[key];
        ++tile.version;
        if (dirty_set.insert(key).second) dirty_queue.push_back(key);
    }

    // Volumenes y baldosas activas.
    void scanVolumes(ecs::World& world) {
        std::vector<Aabb> now;
        std::vector<std::uint64_t> stable;
        Hasher h;
        for (const entt::entity handle : world.registry().view<NavMeshBounds>()) {
            const ecs::Entity e = world.wrap(handle);
            if (!e.activeInHierarchy()) continue;
            const NavMeshBounds& b = e.get<NavMeshBounds>();
            Aabb box;
            const Mat4 m = navWorld(e);
            for (int i = 0; i < 8; ++i) {
                box.add(transformPoint(m, Vec3{((i & 1) ? 0.5f : -0.5f) * std::abs(b.size.x),
                                               ((i & 2) ? 0.5f : -0.5f) * std::abs(b.size.y),
                                               ((i & 4) ? 0.5f : -0.5f) * std::abs(b.size.z)}));
            }
            now.push_back(box);
            h.add(box);
            StableHash s;
            s.u64(chainHash(e));
            s.vec3(b.size);
            stable.push_back(s.value);
        }
        if (h.value == volumes_signature && now.size() == volumes.size()) {
            volume_hashes = std::move(stable);
            return;
        }
        volumes_signature = h.value;

        // Baldosas que tocan algun volumen.
        const float tile = settings.tileWorldSize();
        std::unordered_set<TileKey> active;
        for (const Aabb& box : now) {
            const int x0 = static_cast<int>(std::floor(box.min.x / tile));
            const int x1 = static_cast<int>(std::floor(box.max.x / tile));
            const int z0 = static_cast<int>(std::floor(box.min.z / tile));
            const int z1 = static_cast<int>(std::floor(box.max.z / tile));
            const std::int64_t count = static_cast<std::int64_t>(x1 - x0 + 1) * (z1 - z0 + 1);
            if (count > 1'000'000) {
                std::cerr << "[Navegacion] Volumen demasiado grande para cell_size/tile_size (" << count
                          << " baldosas): se ignora\n";
                continue;
            }
            for (int z = z0; z <= z1; ++z) {
                for (int x = x0; x <= x1; ++x) active.insert(tileKey(x, z));
            }
        }
        // Las que dejan de estar: fuera de la malla.
        for (auto it = tiles.begin(); it != tiles.end();) {
            if (!active.contains(it->first)) {
                removeTileData(it->first);
                it = tiles.erase(it);
            } else {
                ++it;
            }
        }
        const bool grew = static_cast<int>(active.size()) > max_tiles;
        active_tiles = std::move(active);
        // Los cubos de las fuentes dependen de las baldosas activas.
        for (auto& [handle, src] : sources) src.bucket_tile = 0.0f;
        if (layers.empty() || layers[0]->navmesh == nullptr || grew) {
            createMesh(static_cast<int>(active_tiles.size()));
            for (const TileKey key : active_tiles) markTile(key);
        } else {
            // Todas las baldosas de los volumenes viejos y nuevos (la altura
            // del volumen cambia la malla de toda su columna).
            for (const Aabb& box : volumes) markArea(box);
            for (const Aabb& box : now) markArea(box);
        }
        volumes = std::move(now);
        volume_hashes = std::move(stable);
        for (auto& layer : layers) layer->debug_dirty = true;
    }

    void scanModifiers(ecs::World& world) {
        std::unordered_set<Uuid> seen;
        for (const entt::entity handle : world.registry().view<NavModifier>()) {
            const ecs::Entity e = world.wrap(handle);
            if (!e.activeInHierarchy()) continue;
            const NavModifier& m = e.get<NavModifier>();
            unsigned char area_id = RC_NULL_AREA;
            bool active = true;
            if (m.area == NavArea::Avoid) {
                area_id = kAreaAvoid;
            } else if (m.area == NavArea::Custom) {
                const int area = settings.findArea(m.area_name);
                if (area < 0) {
                    warnOnce("Modificador con un area que no existe en el proyecto: \"" + m.area_name + "\" (no hace nada)");
                    active = false;
                } else {
                    area_id = recastArea(area);
                }
            }
            Hasher h;
            h.add(navWorld(e));
            h.add(m.size);
            h.add(m.area);
            h.add(area_id);
            h.add(active);
            seen.insert(e.uuid());
            Modifier& mod = modifiers[e.uuid()];
            if (mod.signature == h.value) continue;
            if (mod.signature != 0) markArea(mod.bounds);
            mod.signature = h.value;
            mod.area_id = area_id;
            mod.active = active;
            StableHash s;
            s.u64(chainHash(e));
            s.vec3(m.size);
            s.u64(area_id);
            s.u64(active ? 1u : 0u);
            mod.stable = s.value;
            mod.bounds = Aabb{};
            std::vector<std::pair<float, float>> xz;
            const Mat4 w = navWorld(e);
            for (int i = 0; i < 8; ++i) {
                const Vec3 p = transformPoint(w, Vec3{((i & 1) ? 0.5f : -0.5f) * std::abs(m.size.x),
                                                      ((i & 2) ? 0.5f : -0.5f) * std::abs(m.size.y),
                                                      ((i & 4) ? 0.5f : -0.5f) * std::abs(m.size.z)});
                mod.bounds.add(p);
                xz.emplace_back(p.x, p.z);
            }
            mod.footprint.clear();
            for (const auto& [x, z] : convexHullXz(std::move(xz))) {
                mod.footprint.insert(mod.footprint.end(), {x, 0.0f, z});
            }
            markArea(mod.bounds);
        }
        for (auto it = modifiers.begin(); it != modifiers.end();) {
            if (!seen.contains(it->first)) {
                markArea(it->second.bounds);
                it = modifiers.erase(it);
            } else {
                ++it;
            }
        }
    }

    // Enlaces (NavMeshLink): sus conexiones y las baldosas de sus inicios.
    void scanLinks(ecs::World& world) {
        const std::uint64_t frame = ++link_frame;
        for (const entt::entity handle : world.registry().view<NavMeshLink>()) {
            const ecs::Entity e = world.wrap(handle);
            if (!e.activeInHierarchy()) continue;
            const NavMeshLink& c = e.get<NavMeshLink>();
            int area = settings.findArea(c.area);
            if (area < 0) {
                warnOnce("Enlace con un area que no existe en el proyecto: \"" + c.area + "\" (se usa Suelo)");
                area = kNavAreaGround;
            }
            const unsigned char area_id = c.cost >= 0.0f
                                              ? static_cast<unsigned char>(kFirstLinkCostArea + linkCostSlot(c.cost))
                                              : recastArea(area);
            const Mat4 m = navWorld(e);
            Hasher h;
            h.add(m);
            h.add(c.start);
            h.add(c.end);
            h.add(c.width);
            h.add(c.bidirectional);
            h.add(area);
            h.add(area_id);
            auto [it, inserted] = links.try_emplace(e.uuid());
            Link& link = it->second;
            link.seen_frame = frame;
            if (!inserted && link.signature == h.value) continue;
            if (!inserted) markArea(link.starts);
            link.signature = h.value;
            link.area = area;
            link.user = linkUserId(e.uuid());
            link_ids[link.user] = e.uuid();
            link.cons.clear();
            link.starts = Aabb{};
            const Vec3 a = transformPoint(m, c.start);
            const Vec3 b = transformPoint(m, c.end);
            // Con ancho: varias conexiones a lo largo de la perpendicular (en XZ).
            Vec3 side{-(b.z - a.z), 0.0f, b.x - a.x};
            if (core::length(side) < 1e-4f) side = transformPoint(m, Vec3{1.0f, 0.0f, 0.0f}) - transformPoint(m, Vec3{});
            side.y = 0.0f;
            side = core::length(side) > 1e-4f ? core::normalize(side) : Vec3{1.0f, 0.0f, 0.0f};
            const int count = c.width > 0.01f ? std::clamp(static_cast<int>(std::ceil(c.width)) + 1, 2, 8) : 1;
            for (int k = 0; k < count; ++k) {
                const float offset = count == 1 ? 0.0f : (static_cast<float>(k) / static_cast<float>(count - 1) - 0.5f) * c.width;
                LinkCon con;
                con.a = a + side * offset;
                con.b = b + side * offset;
                con.bidirectional = c.bidirectional;
                con.area_id = area_id;
                con.flags = areaFlag(area);
                con.user = link.user;
                link.cons.push_back(con);
                link.starts.add(con.a);
            }
            StableHash s;
            s.u64(chainHash(e));
            s.vec3(c.start);
            s.vec3(c.end);
            s.f32(c.width);
            s.u64(c.bidirectional ? 1u : 0u);
            s.i32(area);
            s.u64(area_id);
            s.u64(link.user);
            link.stable = s.value;
            markArea(link.starts);
        }
        for (auto it = links.begin(); it != links.end();) {
            if (it->second.seen_frame != frame) {
                markArea(it->second.starts);
                if (const auto id = link_ids.find(it->second.user); id != link_ids.end() && id->second == it->first) {
                    link_ids.erase(id);
                }
                it = links.erase(it);
            } else {
                ++it;
            }
        }
    }

    void scanSources(ecs::World& world, float delta_seconds) {
        // Sin conjuntos hash por frame (con miles de colliders se notan).
        candidates.clear();
        auto& reg = world.registry();
        const auto gather = [&](auto view) { candidates.insert(candidates.end(), view.begin(), view.end()); };
        gather(reg.view<physics::BoxCollider>());
        gather(reg.view<physics::SphereCollider>());
        gather(reg.view<physics::CapsuleCollider>());
        gather(reg.view<physics::MeshCollider>());
        gather(reg.view<physics::PlaneCollider>());
        gather(reg.view<terrain::Terrain>());
        std::sort(candidates.begin(), candidates.end());
        candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());

        const std::uint64_t frame = ++scan_frame;
        for (const entt::entity handle : candidates) {
            const ecs::Entity e = world.wrap(handle);
            if (excluded(e)) continue;
            const asset::ModelData* mesh = nullptr;
            std::shared_ptr<const terrain::TerrainData> terrain_data;
            const std::uint64_t signature = signatureOf(e, mesh, terrain_data);
            if (signature == 0) continue;
            auto [it, inserted] = sources.try_emplace(e.uuid());
            Source& src = it->second;
            src.seen_frame = frame;
            if (!inserted && src.signature == signature) {
                src.pending_signature = 0;
                continue;
            }
            // Malla grande en movimiento: se espera a que se quede quieta.
            if (!inserted && src.tris.size() / 3 > kSettleTriangles) {
                if (src.pending_signature != signature) {
                    src.pending_signature = signature;
                    src.pending_time = 0.0f;
                    continue;
                }
                src.pending_time += delta_seconds;
                if (src.pending_time < kSettleSeconds) continue;
            }
            if (!inserted) markArea(src.bounds);
            src.signature = signature;
            src.pending_signature = 0;
            buildSource(e, src, mesh, terrain_data);
            markArea(src.bounds);
        }
        for (auto it = sources.begin(); it != sources.end();) {
            if (it->second.seen_frame != frame) {
                markArea(it->second.bounds);
                it = sources.erase(it);
            } else {
                ++it;
            }
        }
    }

    // ---------------------------------------------------------------- horneado
    // Columna (sin borde) y zona con borde de una baldosa, y su caja de
    // generacion. false si ningun volumen la toca.
    bool tileBox(TileKey key, Aabb& column, Aabb& area, float* bmin, float* bmax, std::vector<Aabb>* touching) const {
        const float size = settings.tileWorldSize();
        const int x = tileX(key), z = tileZ(key);
        column = Aabb{};
        column.add(Vec3{static_cast<float>(x) * size, -kBig, static_cast<float>(z) * size});
        column.add(Vec3{static_cast<float>(x + 1) * size, kBig, static_cast<float>(z + 1) * size});
        float ymin = kBig, ymax = -kBig;
        bool any = false;
        for (const Aabb& v : volumes) {
            if (!v.overlapsXz(column)) continue;
            any = true;
            if (touching != nullptr) touching->push_back(v);
            ymin = std::min(ymin, v.min.y);
            ymax = std::max(ymax, v.max.y);
        }
        if (!any) return false;
        bmin[0] = static_cast<float>(x) * size;
        bmin[1] = ymin;
        bmin[2] = static_cast<float>(z) * size;
        bmax[0] = static_cast<float>(x + 1) * size;
        bmax[1] = ymax;
        bmax[2] = static_cast<float>(z + 1) * size;
        const float border = maxBorder();
        area = Aabb{};
        area.add(Vec3{bmin[0] - border, ymin, bmin[2] - border});
        area.add(Vec3{bmax[0] + border, ymax, bmax[2] + border});
        return true;
    }

    // Hash estable de todo lo que entra en una baldosa salvo el tipo de agente
    // (sumas: los mapas por UUID no tienen un orden fijo).
    std::uint64_t tileInputs(TileKey key, const Aabb& area, const Aabb& column) {
        StableHash h;
        h.u64(kBuilderVersion);
        h.i32(tileX(key));
        h.i32(tileZ(key));
        h.vec3(nav_offset);
        std::uint64_t sum = 0, count = 0;
        for (std::size_t i = 0; i < volumes.size() && i < volume_hashes.size(); ++i) {
            if (!volumes[i].overlapsXz(column)) continue;
            sum += mix64(volume_hashes[i] + 1);
            ++count;
        }
        h.u64(sum);
        h.u64(count);
        sum = count = 0;
        for (const auto& [id, m] : modifiers) {
            if (!m.active || !m.bounds.overlapsXz(area)) continue;
            sum += mix64(m.stable + 2);
            ++count;
        }
        h.u64(sum);
        h.u64(count);
        sum = count = 0;
        for (auto& [id, src] : sources) {
            if (!src.bounds.overlapsXz(area)) continue;
            sum += mix64(sourceHash(src) + 3);
            ++count;
        }
        h.u64(sum);
        h.u64(count);
        sum = count = 0;
        for (const auto& [id, link] : links) {
            if (!link.starts.overlapsXz(area)) continue;
            bool inside = false;
            for (const LinkCon& c : link.cons) inside = inside || area.containsXz(c.a);
            if (!inside) continue;
            sum += mix64(link.stable + 4);
            ++count;
        }
        h.u64(sum);
        h.u64(count);
        return h.value;
    }

    // ... y con los ajustes del tipo de agente: el hash de la baldosa en el .crnav.
    static std::uint64_t layerTileHash(const Layer& L, std::uint64_t inputs) { return settingsTileHash(L.settings, inputs); }

    static std::uint64_t settingsTileHash(const NavigationSettings& s, std::uint64_t inputs) {
        StableHash h;
        h.u64(inputs);
        h.f32(s.cell_size);
        h.f32(s.cell_height);
        h.i32(s.tile_size);
        h.f32(s.min_region_area);
        h.f32(s.detail_sample_distance);
        h.f32(s.detail_max_error);
        h.f32(s.agent_radius);
        h.f32(s.agent_height);
        h.f32(s.max_step_height);
        h.f32(s.max_slope);
        return h.value | 1u;
    }

    static std::uint64_t settingsHash(const NavigationSettings& s) { return settingsTileHash(s, 0); }

    // La baldosa de este tipo esta en el .crnav con las mismas entradas: se
    // mete ya (sin generar).
    bool tryBaked(int i, TileKey key, const Aabb& area, const Aabb& column, std::uint64_t& inputs, bool& inputs_ready) {
        if (baked.empty() || !g_use_baked_mesh.get()) return false;
        Layer& L = *layers[static_cast<std::size_t>(i)];
        const auto layer_it = baked.find(L.key);
        if (layer_it == baked.end()) {
            ++bake_status.rebuilt;
            return false;
        }
        const auto tile_it = layer_it->second.find(key);
        if (tile_it == layer_it->second.end()) {
            ++bake_status.rebuilt;
            return false;
        }
        if (!inputs_ready) {
            inputs = tileInputs(key, area, column);
            inputs_ready = true;
        }
        const std::uint64_t hash = layerTileHash(L, inputs);
        for (const NavBakeTile& t : tile_it->second) {
            if (t.hash != hash) continue;
            std::vector<std::uint8_t> raw;
            if (!navTileData(t, raw)) break;  // rota: se genera
            unsigned char* data = nullptr;
            if (!raw.empty()) {
                const auto* header = reinterpret_cast<const dtMeshHeader*>(raw.data());
                if (raw.size() < sizeof(dtMeshHeader) || header->magic != DT_NAVMESH_MAGIC ||
                    header->version != DT_NAVMESH_VERSION || header->x != tileX(key) || header->y != tileZ(key)) {
                    break;
                }
                data = static_cast<unsigned char*>(dtAlloc(static_cast<int>(raw.size()), DT_ALLOC_PERM));
                if (data == nullptr) break;
                std::memcpy(data, raw.data(), raw.size());
            }
            addTileData(i, key, data, static_cast<int>(raw.size()), true);
            ++bake_status.reused;
            return true;
        }
        ++bake_status.rebuilt;
        return false;
    }

    // ---------------------------------------------------------------- baldosas
    void removeLayerTile(Layer& L, TileKey key) {
        if (L.navmesh != nullptr) {
            const dtTileRef ref = L.navmesh->getTileRefAt(tileX(key), tileZ(key), 0);
            if (ref != 0) L.navmesh->removeTile(ref, nullptr, nullptr);
        }
        L.tiles.erase(key);
        L.debug_dirty = true;
    }

    void removeTileData(TileKey key) {
        for (auto& layer : layers) removeLayerTile(*layer, key);
    }

    // Mete los datos (dtAlloc; la malla se queda con ellos) de una baldosa de
    // un tipo; nullptr = baldosa sin malla.
    void addTileData(int i, TileKey key, unsigned char* data, int size, bool from_bake) {
        Layer& L = *layers[static_cast<std::size_t>(i)];
        removeLayerTile(L, key);
        LayerTile& tile = L.tiles[key];
        tile.built = true;
        tile.baked = from_bake;
        if (data == nullptr) return;
        dtTileRef ref = 0;
        if (L.navmesh == nullptr || dtStatusFailed(L.navmesh->addTile(data, size, DT_TILE_FREE_DATA, 0, &ref))) {
            dtFree(data);
            return;
        }
        tile.has_data = true;
        tile.bytes = static_cast<std::size_t>(size);
        // Los triangulos para dibujar solo se hacen si alguien dibuja la
        // malla (debugMesh -> rebuildDebug, que rehace todas); aqui solo lo
        // que pide stats().
        const dtMeshTile* added = L.navmesh->getTileByRef(ref);
        tile.polygons = added != nullptr && added->header != nullptr ? added->header->polyCount : 0;
    }

    void dispatch() {
        if (layers.empty() || layers[0]->navmesh == nullptr || volumes.empty()) {
            dirty_queue.clear();
            dirty_set.clear();
            return;
        }
        const auto start = std::chrono::steady_clock::now();
        const int limit = static_cast<int>(workers.size()) * 3;
        std::size_t scanned = dirty_queue.size();
        while (!dirty_queue.empty() && scanned-- > 0) {
            if (in_flight >= limit) break;
            if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > kGatherBudgetMs) {
                break;
            }
            const TileKey key = dirty_queue.front();
            dirty_queue.pop_front();
            if (!active_tiles.contains(key)) {
                dirty_set.erase(key);
                continue;
            }
            TileState& tile = tiles[key];
            if (tile.in_flight) {
                dirty_queue.push_back(key);  // se relanza cuando vuelva
                continue;
            }
            dirty_set.erase(key);

            auto job = std::make_unique<TileJob>();
            job->x = tileX(key);
            job->z = tileZ(key);
            job->version = tile.version;
            job->epoch = epoch;
            Aabb column, area;
            if (!tileBox(key, column, area, job->bmin, job->bmax, &job->volumes)) continue;
            // Malla horneada: los tipos cuya baldosa coincide se cargan ya.
            std::uint64_t inputs = 0;
            bool inputs_ready = false;
            for (int i = 0; i < static_cast<int>(layers.size()); ++i) {
                if (tryBaked(i, key, area, column, inputs, inputs_ready)) continue;
                job->layers.push_back(i);
                job->settings.push_back(layers[static_cast<std::size_t>(i)]->settings);
            }
            if (job->layers.empty()) {
                ++built_once;
                continue;
            }
            job->terrain_area = area;
            job->terrain_cell = settings.cell_size;
            gather(key, area, job->geometry, g_async_terrain_gather.get() ? &job->terrains : nullptr);
            for (const auto& [handle, m] : modifiers) {
                if (m.active && m.bounds.overlapsXz(area)) job->modifiers.push_back(m);
            }
            // Orden fijo (el mapa no lo tiene): las areas antes, los que bloquean al final.
            std::sort(job->modifiers.begin(), job->modifiers.end(), [](const Modifier& a, const Modifier& b) {
                const bool block_a = a.area_id == RC_NULL_AREA, block_b = b.area_id == RC_NULL_AREA;
                if (block_a != block_b) return block_b;
                if (a.area_id != b.area_id) return a.area_id < b.area_id;
                return a.stable < b.stable;
            });
            for (const auto& [handle, link] : links) {
                if (!link.starts.overlapsXz(area)) continue;
                for (const LinkCon& c : link.cons) {
                    if (area.containsXz(c.a)) job->links.push_back(c);
                }
            }
            std::sort(job->links.begin(), job->links.end(), [](const LinkCon& a, const LinkCon& b) {
                if (a.user != b.user) return a.user < b.user;
                if (a.a.x != b.a.x) return a.a.x < b.a.x;
                return a.a.z < b.a.z;
            });
            tile.in_flight = true;
            ++in_flight;
            {
                std::lock_guard lock(mutex);
                jobs.push_back(std::move(job));
            }
            wake.notify_one();
        }
    }

    void collect() {
        std::vector<TileResult> done;
        {
            std::lock_guard lock(mutex);
            done.swap(results);
        }
        for (TileResult& r : done) {
            const TileKey key = tileKey(r.x, r.z);
            in_flight = std::max(in_flight - 1, 0);
            if (r.epoch != epoch) {
                // De antes de un resetTiles/clear (otra escena): ni entra ni
                // toca la baldosa de ahora (puede tener su propio trabajo en marcha).
                freeResult(r);
                continue;
            }
            auto it = tiles.find(key);
            if (it == tiles.end()) {
                freeResult(r);
                continue;
            }
            TileState& tile = it->second;
            tile.in_flight = false;
            last_tile_ms = r.milliseconds;
            if (r.version != tile.version || layers.empty() || layers[0]->navmesh == nullptr) {
                freeResult(r);  // vieja: ya hay otra en la cola
                continue;
            }
            ++built_once;
            for (LayerResult& l : r.layers) {
                if (layerPtr(l.layer) == nullptr) {
                    dtFree(l.data);
                } else {
                    addTileData(l.layer, key, l.data, l.size, false);
                }
                l.data = nullptr;
            }
        }
    }

    // Triangulos de detalle, bordes y enlaces de una baldosa ya metida.
    void buildTileDebug(Layer& L, dtTileRef ref, LayerTile& state) {
        const dtMeshTile* tile = L.navmesh->getTileByRef(ref);
        state.triangles.clear();
        state.areas.clear();
        state.edges.clear();
        state.links.clear();
        state.polygons = 0;
        if (tile == nullptr || tile->header == nullptr) return;
        state.polygons = tile->header->polyCount;
        const Vec3 up{0.0f, kDrawOffset, 0.0f};
        for (int i = 0; i < tile->header->polyCount; ++i) {
            const dtPoly& poly = tile->polys[i];
            if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION) {
                if (offMeshConnected(tile, poly)) {
                    const float* a = &tile->verts[poly.verts[0] * 3];
                    const float* b = &tile->verts[poly.verts[1] * 3];
                    state.links.push_back(Vec3{a[0], a[1], a[2]} + up * 2.0f);
                    state.links.push_back(Vec3{b[0], b[1], b[2]} + up * 2.0f);
                }
                continue;
            }
            const dtPolyDetail& pd = tile->detailMeshes[i];
            const std::uint8_t area = static_cast<std::uint8_t>(std::max(navAreaOf(poly.getArea()), 0));
            for (int j = 0; j < pd.triCount; ++j) {
                const unsigned char* t = &tile->detailTris[(pd.triBase + static_cast<unsigned int>(j)) * 4];
                for (int k = 0; k < 3; ++k) {
                    const float* v = t[k] < poly.vertCount
                                         ? &tile->verts[poly.verts[t[k]] * 3]
                                         : &tile->detailVerts[(pd.vertBase + t[k] - poly.vertCount) * 3];
                    state.triangles.push_back(Vec3{v[0], v[1], v[2]} + up);
                }
                state.areas.push_back(area);
            }
            // Bordes: aristas sin vecino (ni en esta baldosa ni en la de al lado).
            for (int j = 0; j < poly.vertCount; ++j) {
                bool boundary = poly.neis[j] == 0;
                if (!boundary && (poly.neis[j] & DT_EXT_LINK)) {
                    boundary = true;
                    for (unsigned int l = poly.firstLink; l != DT_NULL_LINK; l = tile->links[l].next) {
                        if (tile->links[l].edge == j) {
                            boundary = false;
                            break;
                        }
                    }
                }
                if (!boundary) continue;
                const float* a = &tile->verts[poly.verts[j] * 3];
                const float* b = &tile->verts[poly.verts[(j + 1) % poly.vertCount] * 3];
                state.edges.push_back(Vec3{a[0], a[1], a[2]} + up * 1.5f);
                state.edges.push_back(Vec3{b[0], b[1], b[2]} + up * 1.5f);
            }
        }
    }

    // Las baldosas vecinas no rehacen sus bordes al llegar esta; se refresca
    // el dibujo de todas al rehacer el conjunto (barato: solo copia).
    void rebuildDebug(Layer& L) {
        if (!L.debug_dirty) return;
        L.debug_dirty = false;
        L.debug.triangles.clear();
        L.debug.triangle_area.clear();
        L.debug.edges.clear();
        L.debug.links.clear();
        if (L.navmesh != nullptr) {
            for (auto& [key, tile] : L.tiles) {
                if (!tile.has_data) continue;
                const dtTileRef ref = L.navmesh->getTileRefAt(tileX(key), tileZ(key), 0);
                if (ref != 0) buildTileDebug(L, ref, tile);
                L.debug.triangles.insert(L.debug.triangles.end(), tile.triangles.begin(), tile.triangles.end());
                L.debug.triangle_area.insert(L.debug.triangle_area.end(), tile.areas.begin(), tile.areas.end());
                L.debug.edges.insert(L.debug.edges.end(), tile.edges.begin(), tile.edges.end());
                L.debug.links.insert(L.debug.links.end(), tile.links.begin(), tile.links.end());
            }
        }
        L.debug.version = ++debug_counter;
    }

    // Conexiones de enlace enganchadas por los dos lados.
    static int connectedLinks(const Layer& L) {
        if (L.navmesh == nullptr) return 0;
        const dtNavMesh* mesh = L.navmesh;
        int count = 0;
        for (int i = 0; i < mesh->getMaxTiles(); ++i) {
            const dtMeshTile* tile = mesh->getTile(i);
            if (tile == nullptr || tile->header == nullptr) continue;
            for (int c = 0; c < tile->header->offMeshConCount; ++c) {
                if (offMeshConnected(tile, tile->polys[tile->offMeshCons[c].poly])) ++count;
            }
        }
        return count;
    }

    NavStats layerStats(int i) const {
        NavStats s;
        const Layer* L = layerPtr(i);
        if (L == nullptr) return s;
        for (const auto& [key, tile] : L->tiles) {
            if (!tile.has_data) continue;
            ++s.tiles;
            s.polygons += tile.polygons;
            s.memory_bytes += tile.bytes;
            if (tile.baked) ++s.baked_tiles;
        }
        s.links = connectedLinks(*L);
        s.pending_tiles = static_cast<int>(dirty_queue.size()) + in_flight;
        for (const auto& [handle, agent] : agents) {
            if (agent.layer == i) ++s.agents;
        }
        s.last_tile_ms = last_tile_ms;
        return s;
    }

    // ---------------------------------------------------------------- consultas
    bool nearest(const Layer& L, const Vec3& p, dtPolyRef& ref, float out[3], float extent_xz = 2.0f,
                 float extent_y = 4.0f, const dtQueryFilter* filter = nullptr) const {
        if (L.query == nullptr) return false;
        const float center[3] = {p.x, p.y, p.z};
        const float extents[3] = {extent_xz, extent_y, extent_xz};
        ref = 0;
        return dtStatusSucceed(L.query->findNearestPoly(center, extents, filter != nullptr ? filter : &L.filter, &ref, out)) &&
               ref != 0;
    }

    const Layer& layerFor(const NavFilter& f) const {
        const Layer* L = layerPtr(f.agent_type);
        return L != nullptr ? *L : *layers.front();
    }

    dtQueryFilter makeFilter(const NavFilter& f) const {
        dtQueryFilter q;
        configureFilter(q, f.area_mask, &f.area_costs);
        return q;
    }

    bool findPath(const Layer& L, const dtQueryFilter& filter, const Vec3& from, const Vec3& to, std::vector<Vec3>& path,
                  bool* partial) const {
        path.clear();
        if (partial != nullptr) *partial = false;
        dtPolyRef start_ref = 0, end_ref = 0;
        float start[3], end[3];
        if (!nearest(L, toNav(from), start_ref, start, 2.0f, 4.0f, &filter) ||
            !nearest(L, toNav(to), end_ref, end, 2.0f, 4.0f, &filter)) {
            return false;
        }
        constexpr int kMaxPolys = 1024;
        std::vector<dtPolyRef> polys(kMaxPolys);
        int count = 0;
        const dtStatus status = L.query->findPath(start_ref, end_ref, start, end, &filter, polys.data(), &count, kMaxPolys);
        if (dtStatusFailed(status) || count == 0) return false;
        const bool is_partial = polys[static_cast<std::size_t>(count - 1)] != end_ref || dtStatusDetail(status, DT_PARTIAL_RESULT);
        if (partial != nullptr) *partial = is_partial;
        float target[3];
        dtVcopy(target, end);
        if (is_partial) {
            L.query->closestPointOnPoly(polys[static_cast<std::size_t>(count - 1)], end, target, nullptr);
        }
        constexpr int kMaxPoints = 256;
        std::vector<float> points(kMaxPoints * 3);
        int npoints = 0;
        L.query->findStraightPath(start, target, polys.data(), count, points.data(), nullptr, nullptr, &npoints, kMaxPoints);
        for (int i = 0; i < npoints; ++i) {
            path.push_back(fromNav(Vec3{points[static_cast<std::size_t>(i) * 3], points[static_cast<std::size_t>(i) * 3 + 1],
                                        points[static_cast<std::size_t>(i) * 3 + 2]}));
        }
        return !path.empty();
    }

    bool projectPoint(const Layer& L, const dtQueryFilter& filter, const Vec3& point, Vec3& result, float extent) const {
        dtPolyRef ref = 0;
        float out[3];
        if (!nearest(L, toNav(point), ref, out, extent, extent, &filter)) return false;
        result = fromNav(Vec3{out[0], out[1], out[2]});
        return true;
    }

    bool randomPoint(const Layer& L, const dtQueryFilter& filter, const Vec3& center, float radius, Vec3& result) const {
        dtPolyRef ref = 0;
        float start[3];
        if (!nearest(L, toNav(center), ref, start, std::max(radius, 2.0f), 4.0f, &filter)) return false;
        // Detour elige un poligono que toca el circulo y un punto cualquiera de
        // el: puede caer fuera del radio. Se repite hasta que cae dentro.
        const float r = std::max(radius, 0.01f);
        for (int attempt = 0; attempt < 32; ++attempt) {
            dtPolyRef random_ref = 0;
            float point[3];
            if (dtStatusFailed(L.query->findRandomPointAroundCircle(ref, start, r, &filter, frand, &random_ref, point))) {
                return false;
            }
            const float dx = point[0] - start[0], dz = point[2] - start[2];
            if (dx * dx + dz * dz <= r * r) {
                result = fromNav(Vec3{point[0], point[1], point[2]});
                return true;
            }
        }
        result = fromNav(Vec3{start[0], start[1], start[2]});
        return true;
    }

    bool raycast(const Layer& L, const dtQueryFilter& filter, const Vec3& from, const Vec3& to, Vec3* hit) const {
        dtPolyRef ref = 0;
        float start[3];
        if (!nearest(L, toNav(from), ref, start, 2.0f, 4.0f, &filter)) {
            if (hit != nullptr) *hit = from;
            return false;
        }
        const Vec3 to_nav = toNav(to);
        const float end[3] = {to_nav.x, to_nav.y, to_nav.z};
        float t = 0.0f;
        float normal[3];
        dtPolyRef path[256];
        int count = 0;
        L.query->raycast(ref, start, end, &filter, &t, normal, path, &count, 256);
        if (t > 1.0f) return true;  // FLT_MAX: llega sin chocar
        if (hit != nullptr) {
            *hit = fromNav(Vec3{start[0] + (end[0] - start[0]) * t, start[1] + (end[1] - start[1]) * t,
                                start[2] + (end[2] - start[2]) * t});
        }
        return false;
    }

    // ---------------------------------------------------------------- agentes
    dtCrowdAgentParams crowdParams(const NavAgent& a, int slot) const {
        dtCrowdAgentParams p{};
        p.radius = std::max(a.radius, 0.05f);
        p.height = std::max(a.height, 0.1f);
        p.maxAcceleration = std::max(a.acceleration, 0.1f);
        p.maxSpeed = std::max(a.speed, 0.0f);
        p.collisionQueryRange = p.radius * 12.0f;
        p.pathOptimizationRange = p.radius * 30.0f;
        p.separationWeight = 2.0f;
        p.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_TOPO;
        // Los atajos por visibilidad usan el raycast de Detour, que no mira los
        // costes: cruzarian las areas caras. Sin areas del proyecto ni costes
        // propios, como siempre.
        if (slot == 0 && settings.areas.empty()) p.updateFlags |= DT_CROWD_OPTIMIZE_VIS;
        if (a.avoidance) p.updateFlags |= DT_CROWD_OBSTACLE_AVOIDANCE | DT_CROWD_SEPARATION;
        p.obstacleAvoidanceType = 3;
        p.queryFilterType = static_cast<unsigned char>(slot);
        return p;
    }

    static bool sameParams(const NavAgent& a, const NavAgent& b) {
        return a.speed == b.speed && a.acceleration == b.acceleration && a.radius == b.radius && a.height == b.height &&
               a.avoidance == b.avoidance && a.agent_type == b.agent_type && sameAreas(a.areas, b.areas);
    }

    int layerOf(const NavAgent& a) const {
        if (a.agent_type.empty()) return 0;
        const int type = settings.findAgentType(a.agent_type);
        if (type < 0 || type >= static_cast<int>(layers.size())) {
            warnOnce("Tipo de agente desconocido: \"" + a.agent_type + "\" (se usa el principal)");
            return 0;
        }
        return type;
    }

    // Filtro de la multitud para los costes y la mascara del agente (0 = el del proyecto).
    int acquireSlot(Layer& L, const NavAgent& comp) {
        if (comp.areas.empty() || L.crowd == nullptr) return 0;
        std::uint32_t mask = kNavAllAreas;
        std::array<float, kNavAreaCount> costs;
        costs.fill(-1.0f);
        bool any = false;
        for (const NavAreaOverride& o : comp.areas) {
            const int area = settings.findArea(o.area);
            if (area < 0) {
                warnOnce("Agente con un area que no existe en el proyecto: \"" + o.area + "\"");
                continue;
            }
            if (!o.walkable) {
                mask &= ~(1u << static_cast<unsigned>(area));
                any = true;
            }
            if (o.cost >= 0.0f) {
                costs[static_cast<std::size_t>(area)] = o.cost;
                any = true;
            }
        }
        if (!any) return 0;
        StableHash h;
        h.u64(mask);
        for (const float c : costs) h.f32(c);
        for (std::size_t k = 0; k < L.slots.size(); ++k) {
            if (L.slots[k].signature == h.value && L.slots[k].users > 0) {
                ++L.slots[k].users;
                return static_cast<int>(k) + 1;
            }
        }
        std::size_t free = L.slots.size();
        for (std::size_t k = 0; k < L.slots.size(); ++k) {
            if (L.slots[k].users == 0) {
                free = k;
                break;
            }
        }
        if (free == L.slots.size()) {
            if (static_cast<int>(L.slots.size()) + 1 >= DT_CROWD_MAX_QUERY_FILTER_TYPE) {
                warnOnce("Mas de 15 combinaciones de costes de area por tipo de agente: los demas usan los del proyecto");
                return 0;
            }
            L.slots.emplace_back();
        }
        FilterSlot& slot = L.slots[free];
        slot.signature = h.value;
        slot.mask = mask;
        slot.costs = costs;
        slot.users = 1;
        configureFilter(*L.crowd->getEditableFilter(static_cast<int>(free) + 1), mask, &costs);
        return static_cast<int>(free) + 1;
    }

    static void releaseSlot(Layer& L, int slot) {
        if (slot > 0 && slot <= static_cast<int>(L.slots.size())) {
            L.slots[static_cast<std::size_t>(slot - 1)].users =
                std::max(0, L.slots[static_cast<std::size_t>(slot - 1)].users - 1);
        }
    }

    const dtQueryFilter* agentFilter(const Layer& L, const Agent& agent) const {
        return L.crowd != nullptr ? L.crowd->getFilter(agent.slot) : &L.filter;
    }

    void sendTarget(Agent& agent) {
        Layer* L = layerPtr(agent.layer);
        if (L == nullptr || L->crowd == nullptr || agent.index < 0 || !agent.has_target) return;
        dtPolyRef ref = 0;
        float pos[3];
        if (nearest(*L, agent.target, ref, pos, 2.0f, 4.0f, agentFilter(*L, agent))) {
            L->crowd->requestMoveTarget(agent.index, ref, pos);
        } else {
            agent.has_target = false;
        }
        agent.target_sent = true;
    }

    int linkArea(std::uint32_t user) const {
        if (const auto id = link_ids.find(user); id != link_ids.end()) {
            if (const auto it = links.find(id->second); it != links.end()) return it->second.area;
        }
        return kNavAreaGround;
    }

    void pushLinkEvent(bool start, entt::entity handle, const LinkMove& m) {
        NavLinkEvent event;
        event.start = start;
        event.agent = handle;
        if (const auto it = link_ids.find(m.user); it != link_ids.end()) event.link = it->second;
        event.from = fromNav(m.start);
        event.to = fromNav(m.end);
        event.area = m.area;
        if (link_events.size() >= kMaxLinkEvents) link_events.erase(link_events.begin());
        link_events.push_back(event);
    }

    void startLinkMove(entt::entity handle, Agent& agent, const Vec3& init, const Vec3& start, const Vec3& end,
                       std::uint32_t user, bool crowd_anim) {
        LinkMove& m = agent.move;
        m = LinkMove{};
        m.active = true;
        m.crowd_anim = crowd_anim;
        m.init = init;
        m.start = start;
        m.end = end;
        m.user = user;
        m.area = linkArea(user);
        const float speed = std::max(agent.params.speed, 0.1f);
        m.approach = core::length(start - init) / speed;
        m.duration = m.approach + std::max(core::length(end - start) / speed, 0.05f);
        pushLinkEvent(true, handle, m);
    }

    static Vec3 linkMovePosition(const LinkMove& m) {
        if (m.t <= 0.0f) return m.init;
        if (m.t < m.approach) return m.init + (m.start - m.init) * (m.t / m.approach);
        const float cross = std::max(m.duration - m.approach, 1e-4f);
        const float u = std::clamp((m.t - m.approach) / cross, 0.0f, 1.0f);
        return m.start + (m.end - m.start) * u;
    }

    void finishLinkMove(entt::entity handle, Agent& agent, dtCrowdAgent& ag) {
        const float end[3] = {agent.move.end.x, agent.move.end.y, agent.move.end.z};
        dtVcopy(ag.npos, end);
        ag.state = DT_CROWDAGENT_STATE_WALKING;
        dtVset(ag.vel, 0.0f, 0.0f, 0.0f);
        dtVset(ag.nvel, 0.0f, 0.0f, 0.0f);
        dtVset(ag.dvel, 0.0f, 0.0f, 0.0f);
        pushLinkEvent(false, handle, agent.move);
        agent.move = LinkMove{};
    }

    // Corta el cruce (teletransporte, quitar el agente). Si DetourCrowd aun lo
    // animaba, su hueco se aparca y el agente vuelve a entrar en la multitud.
    void cancelLinkMove(entt::entity handle, Agent& agent) {
        if (!agent.move.active) return;
        const bool crowd_anim = agent.move.crowd_anim;
        pushLinkEvent(false, handle, agent.move);
        agent.move = LinkMove{};
        Layer* L = layerPtr(agent.layer);
        if (L == nullptr || L->crowd == nullptr || agent.index < 0) return;
        if (crowd_anim) {
            L->crowd->resetMoveTarget(agent.index);
            L->parked.push_back(Parked{agent.index, 0.0f});
            releaseSlot(*L, agent.slot);
            agent.index = -1;
            agent.slot = 0;
            agent.target_sent = false;
            agent.written_valid = false;
            return;
        }
        if (dtCrowdAgent* ag = L->crowd->getEditableAgent(agent.index); ag != nullptr) {
            ag->state = DT_CROWDAGENT_STATE_WALKING;
            dtVset(ag->vel, 0.0f, 0.0f, 0.0f);
            dtVset(ag->nvel, 0.0f, 0.0f, 0.0f);
            dtVset(ag->dvel, 0.0f, 0.0f, 0.0f);
        }
    }

    void removeFromCrowd(entt::entity handle, Agent& agent) {
        cancelLinkMove(handle, agent);
        Layer* L = layerPtr(agent.layer);
        if (L != nullptr && L->crowd != nullptr && agent.index >= 0) {
            L->crowd->removeAgent(agent.index);
            releaseSlot(*L, agent.slot);
        }
        agent.index = -1;
        agent.slot = 0;
        agent.target_sent = false;
    }

    // La conexion por la que DetourCrowd subio a un agente (la de ese final).
    static bool findConnectionByEnd(const Layer& L, const float* end, Vec3& start, std::uint32_t& user) {
        if (L.navmesh == nullptr) return false;
        const dtNavMesh* mesh = L.navmesh;
        int tx = 0, tz = 0;
        mesh->calcTileLoc(end, &tx, &tz);
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dx = -1; dx <= 1; ++dx) {
                const dtMeshTile* found[4];
                const int n = mesh->getTilesAt(tx + dx, tz + dz, found, 4);
                for (int k = 0; k < n; ++k) {
                    const dtMeshTile* tile = found[k];
                    if (tile == nullptr || tile->header == nullptr) continue;
                    for (int i = 0; i < tile->header->offMeshConCount; ++i) {
                        const dtOffMeshConnection& con = tile->offMeshCons[i];
                        const dtPoly& poly = tile->polys[con.poly];
                        const float* v0 = &tile->verts[poly.verts[0] * 3];
                        const float* v1 = &tile->verts[poly.verts[1] * 3];
                        if (dtVdistSqr(v1, end) < 1e-6f) {
                            start = Vec3{v0[0], v0[1], v0[2]};
                            user = con.userId;
                            return true;
                        }
                        if ((con.flags & DT_OFFMESH_CON_BIDIR) != 0 && dtVdistSqr(v0, end) < 1e-6f) {
                            start = Vec3{v1[0], v1[1], v1[2]};
                            user = con.userId;
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    }

    // Antes de DetourCrowd::update: avanza los cruces y sube a los enlaces a
    // los que llegan (con las esquinas de ahora y un radio algo mayor que el
    // de DetourCrowd: asi siempre los coge este y no su animacion).
    void stepLinks(int li, float dt) {
        Layer& L = *layers[static_cast<std::size_t>(li)];
        // Sin ningun NavMeshLink en la escena no hay enlaces a los que subir:
        // sin las esquinas de mas por agente y frame (como antes de la 3.0).
        // Si aun queda una conexion de un enlace recien borrado, la sigue
        // afterCrowd (la animacion de DetourCrowd).
        const bool any_links = !links.empty();
        for (auto& [handle, agent] : agents) {
            if (agent.layer != li || agent.index < 0) continue;
            dtCrowdAgent* ag = L.crowd->getEditableAgent(agent.index);
            if (ag == nullptr || !ag->active) continue;
            agent.pre = Vec3{ag->npos[0], ag->npos[1], ag->npos[2]};
            if (agent.move.active) {
                agent.move.t += dt;
                if (agent.move.t >= agent.move.duration && !agent.move.crowd_anim) {
                    finishLinkMove(handle, agent, *ag);
                } else {
                    ag->state = DT_CROWDAGENT_STATE_OFFMESH;
                }
                continue;
            }
            if (!any_links || ag->state != DT_CROWDAGENT_STATE_WALKING ||
                ag->targetState == DT_CROWDAGENT_TARGET_NONE || ag->targetState == DT_CROWDAGENT_TARGET_VELOCITY ||
                ag->corridor.getPathCount() == 0) {
                continue;
            }
            float verts[DT_CROWDAGENT_MAX_CORNERS * 3];
            unsigned char flags[DT_CROWDAGENT_MAX_CORNERS];
            dtPolyRef polys[DT_CROWDAGENT_MAX_CORNERS];
            const int n = ag->corridor.findCorners(verts, flags, polys, DT_CROWDAGENT_MAX_CORNERS, L.query,
                                                   agentFilter(L, agent));
            if (n == 0 || (flags[n - 1] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) == 0) continue;
            const float trigger = ag->params.radius * 2.25f + 0.05f;
            if (dtVdist2DSqr(ag->npos, &verts[(n - 1) * 3]) >= trigger * trigger) continue;
            dtPolyRef refs[2];
            float start[3], end[3];
            if (!ag->corridor.moveOverOffmeshConnection(polys[n - 1], refs, start, end, L.query)) continue;
            ag->state = DT_CROWDAGENT_STATE_OFFMESH;
            ag->ncorners = 0;
            ag->nneis = 0;
            const dtOffMeshConnection* con = L.navmesh->getOffMeshConnectionByRef(refs[1]);
            startLinkMove(handle, agent, agent.pre, Vec3{start[0], start[1], start[2]}, Vec3{end[0], end[1], end[2]},
                          con != nullptr ? con->userId : 0u, false);
        }
    }

    // Despues de DetourCrowd::update: los cruces mandan sobre la posicion.
    void afterCrowd(int li, float dt) {
        Layer& L = *layers[static_cast<std::size_t>(li)];
        for (auto& [handle, agent] : agents) {
            if (agent.layer != li || agent.index < 0) continue;
            dtCrowdAgent* ag = L.crowd->getEditableAgent(agent.index);
            if (ag == nullptr || !ag->active) continue;
            if (!agent.move.active && ag->state == DT_CROWDAGENT_STATE_OFFMESH) {
                // DetourCrowd lo subio a un enlace por su cuenta (un camino
                // nuevo que empieza junto al enlace): se sigue como los demas.
                Vec3 start{};
                std::uint32_t user = 0;
                const float* end = ag->corridor.getPos();
                if (!findConnectionByEnd(L, end, start, user)) continue;
                startLinkMove(handle, agent, agent.pre, start, Vec3{end[0], end[1], end[2]}, user, true);
            }
            if (!agent.move.active) continue;
            if (agent.move.crowd_anim && ag->state != DT_CROWDAGENT_STATE_OFFMESH) agent.move.crowd_anim = false;
            const Vec3 p = linkMovePosition(agent.move);
            dtVset(ag->npos, p.x, p.y, p.z);
            Vec3 dir = agent.move.t < agent.move.approach ? agent.move.start - agent.move.init : agent.move.end - agent.move.start;
            dir.y = 0.0f;
            const float length = core::length(dir);
            const float speed = std::max(agent.params.speed, 0.1f);
            if (length > 1e-4f) {
                dtVset(ag->vel, dir.x / length * speed, 0.0f, dir.z / length * speed);
            } else {
                dtVset(ag->vel, 0.0f, 0.0f, 0.0f);
            }
            dtVset(ag->nvel, 0.0f, 0.0f, 0.0f);
            dtVset(ag->dvel, 0.0f, 0.0f, 0.0f);
            ag->state = DT_CROWDAGENT_STATE_OFFMESH;
        }
        // Huecos aparcados: fuera en cuanto DetourCrowd acaba su animacion.
        for (auto it = L.parked.begin(); it != L.parked.end();) {
            it->seconds += dt;
            const dtCrowdAgent* p = L.crowd->getAgent(it->index);
            if (p == nullptr || !p->active || p->state != DT_CROWDAGENT_STATE_OFFMESH || it->seconds > 30.0f) {
                if (p != nullptr && p->active) L.crowd->removeAgent(it->index);
                it = L.parked.erase(it);
            } else {
                ++it;
            }
        }
    }

    void updateAgents(ecs::World& w, float dt) {
        const float step = std::clamp(dt, 0.0f, 0.1f);
        std::unordered_set<entt::entity> seen;
        for (const entt::entity handle : w.registry().view<NavAgent>()) {
            const ecs::Entity e = w.wrap(handle);
            if (!e.activeInHierarchy()) continue;
            seen.insert(handle);
            Agent& agent = agents[handle];
            const NavAgent& comp = e.get<NavAgent>();
            const Vec3 feet = toNav(e.worldPosition() - Vec3{0.0f, comp.base_offset, 0.0f});
            const int layer = layerOf(comp);
            if (agent.index >= 0 && agent.layer != layer) removeFromCrowd(handle, agent);  // cambio de tipo
            agent.layer = layer;
            Layer& L = *layers[static_cast<std::size_t>(layer)];
            if (L.crowd == nullptr) continue;
            if (agent.index < 0) {
                const int slot = acquireSlot(L, comp);
                dtPolyRef ref = 0;
                float pos[3];
                if (!nearest(L, feet, ref, pos, 2.0f, 4.0f, L.crowd->getFilter(slot))) {
                    releaseSlot(L, slot);
                    continue;  // aun no hay malla bajo el
                }
                const dtCrowdAgentParams p = crowdParams(comp, slot);
                agent.index = L.crowd->addAgent(pos, &p);
                agent.slot = slot;
                agent.params = comp;
                agent.written_valid = false;
                agent.target_sent = false;
                agent.move = LinkMove{};
                if (agent.index < 0) {
                    releaseSlot(L, slot);
                    agent.slot = 0;
                    continue;
                }
            }
            if (!sameParams(agent.params, comp)) {
                if (!sameAreas(agent.params.areas, comp.areas)) {
                    releaseSlot(L, agent.slot);
                    agent.slot = acquireSlot(L, comp);
                }
                const dtCrowdAgentParams p = crowdParams(comp, agent.slot);
                L.crowd->updateAgentParameters(agent.index, &p);
                agent.params = comp;
            }
            if (agent.has_target && !agent.target_sent) sendTarget(agent);

            // Movido desde fuera (script, fisica): la multitud se entera.
            dtCrowdAgent* ag = L.crowd->getEditableAgent(agent.index);
            if (ag == nullptr || !ag->active) continue;
            if (!agent.written_valid) continue;
            const Vec3 moved = feet - agent.written;
            if (agent.move.active) {
                // Cruzando un enlace: solo un teletransporte de verdad lo corta.
                if (core::length(moved) <= 1.0f) continue;
                cancelLinkMove(handle, agent);
                if (agent.index < 0) continue;  // vuelve a entrar en la multitud el proximo frame
                ag = L.crowd->getEditableAgent(agent.index);
                if (ag == nullptr) continue;
            }
            const float horizontal = std::sqrt(moved.x * moved.x + moved.z * moved.z);
            if (horizontal > 1.0f) {
                dtPolyRef ref = 0;
                float pos[3];
                if (nearest(L, feet, ref, pos, 2.0f, 4.0f, agentFilter(L, agent))) {
                    ag->corridor.reset(ref, pos);
                    dtVcopy(ag->npos, pos);
                    ag->boundary.reset();
                    ag->topologyOptTime = 0.0f;
                    agent.target_sent = false;
                    if (agent.has_target) sendTarget(agent);
                }
            } else if (horizontal > 0.005f) {
                const float pos[3] = {feet.x, feet.y, feet.z};
                ag->corridor.movePosition(pos, L.query, agentFilter(L, agent));
                dtVcopy(ag->npos, ag->corridor.getPos());
            }
        }
        for (auto it = agents.begin(); it != agents.end();) {
            if (!seen.contains(it->first)) {
                removeFromCrowd(it->first, it->second);
                it = agents.erase(it);
            } else {
                ++it;
            }
        }
        for (std::size_t i = 0; i < layers.size(); ++i) {
            Layer& L = *layers[i];
            if (L.crowd == nullptr) continue;
            stepLinks(static_cast<int>(i), step);
            L.crowd->update(step, nullptr);
            afterCrowd(static_cast<int>(i), step);
        }

        for (auto& [handle, agent] : agents) {
            if (agent.index < 0) continue;
            Layer* L = layerPtr(agent.layer);
            if (L == nullptr || L->crowd == nullptr) continue;
            const dtCrowdAgent* ag = L->crowd->getAgent(agent.index);
            if (ag == nullptr || !ag->active) continue;
            ecs::Entity e = w.wrap(handle);
            const NavAgent& comp = e.get<NavAgent>();
            const Vec3 pos{ag->npos[0], ag->npos[1], ag->npos[2]};
            const Vec3 vel{ag->vel[0], ag->vel[1], ag->vel[2]};

            // Llegada.
            if (agent.has_target && !agent.move.active) {
                if (ag->targetState == DT_CROWDAGENT_TARGET_FAILED) {
                    agent.has_target = false;
                } else if (ag->targetState == DT_CROWDAGENT_TARGET_VALID && ag->ncorners > 0 &&
                           (ag->cornerFlags[ag->ncorners - 1] & DT_STRAIGHTPATH_END)) {
                    const float* end = &ag->cornerVerts[(ag->ncorners - 1) * 3];
                    const float dx = end[0] - pos.x, dz = end[2] - pos.z;
                    if (std::sqrt(dx * dx + dz * dz) <= std::max(comp.stopping_distance, 0.02f)) {
                        L->crowd->resetMoveTarget(agent.index);
                        agent.has_target = false;
                        // Se para en el destino (sin la inercia, que a velocidad
                        // alta lo llevaria metros mas alla frenando).
                        dtCrowdAgent* editable = L->crowd->getEditableAgent(agent.index);
                        dtVset(editable->vel, 0.0f, 0.0f, 0.0f);
                        dtVset(editable->nvel, 0.0f, 0.0f, 0.0f);
                        dtVset(editable->dvel, 0.0f, 0.0f, 0.0f);
                    }
                }
            }

            const bool body = physics != nullptr && physics->running() && physics->hasBody(e) &&
                              e.has<physics::Rigidbody>() &&
                              e.get<physics::Rigidbody>().type == physics::BodyType::Dynamic;
            if (body && agent.move.active) {
                // En un enlace la fisica no lo lleva: se coloca (teletransporte) y sin velocidad.
                e.setWorldPosition(fromNav(pos) + Vec3{0.0f, comp.base_offset, 0.0f});
                physics->setLinearVelocity(e, Vec3{});
                agent.written = pos;
            } else if (body) {
                const Vec3 current = physics->linearVelocity(e);
                physics->setLinearVelocity(e, Vec3{vel.x, current.y, vel.z});
                agent.written = toNav(e.worldPosition() - Vec3{0.0f, comp.base_offset, 0.0f});
            } else {
                // Solo si cambio: escribir la misma posicion marcaba como sucia
                // toda la jerarquia del modelo (cientos de huesos por agente)
                // aunque el agente estuviera quieto.
                const Vec3 want = fromNav(pos) + Vec3{0.0f, comp.base_offset, 0.0f};
                const Vec3 now = e.worldPosition();
                if (want.x != now.x || want.y != now.y || want.z != now.z) e.setWorldPosition(want);
                agent.written = pos;
            }
            agent.written_valid = true;

            if (comp.rotate_to_movement && vel.x * vel.x + vel.z * vel.z > 0.01f) {
                const float target = std::atan2(-vel.x, -vel.z) * 57.2957795f;
                Vec3 euler = e.localEulerDegrees();
                float diff = std::fmod(target - euler.y + 540.0f, 360.0f) - 180.0f;
                const float step_deg = comp.turn_speed * dt;
                diff = std::clamp(diff, -step_deg, step_deg);
                euler.y += diff;
                e.setLocalEulerDegrees(euler);
            }
        }
    }

    std::vector<Vec3> cornersOf(const Agent& agent, int max_corners) const {
        std::vector<Vec3> out;
        const Layer* L = layerPtr(agent.layer);
        if (L == nullptr || L->crowd == nullptr || agent.index < 0 || L->query == nullptr) return out;
        const dtCrowdAgent* ag = L->crowd->getAgent(agent.index);
        if (ag == nullptr || !ag->active || ag->targetState != DT_CROWDAGENT_TARGET_VALID) return out;
        std::vector<float> verts(static_cast<std::size_t>(max_corners) * 3);
        std::vector<unsigned char> flags(static_cast<std::size_t>(max_corners));
        std::vector<dtPolyRef> refs(static_cast<std::size_t>(max_corners));
        // findCorners no es const: copia del pasillo.
        dtPathCorridor corridor;
        // setCorridor exige npath < capacidad (estricto): un hueco de mas.
        corridor.init(ag->corridor.getPathCount() + 1);
        corridor.reset(ag->corridor.getFirstPoly(), ag->npos);
        corridor.setCorridor(ag->corridor.getTarget(), ag->corridor.getPath(), ag->corridor.getPathCount());
        const int n = corridor.findCorners(verts.data(), flags.data(), refs.data(), max_corners, L->query,
                                           agentFilter(*L, agent));
        out.push_back(Vec3{ag->npos[0], ag->npos[1], ag->npos[2]});
        for (int i = 0; i < n; ++i) {
            out.push_back(Vec3{verts[static_cast<std::size_t>(i) * 3], verts[static_cast<std::size_t>(i) * 3 + 1],
                               verts[static_cast<std::size_t>(i) * 3 + 2]});
        }
        return out;
    }
};

// ================================================================================

NavigationSystem::NavigationSystem() : impl_(std::make_unique<Impl>()) {}
NavigationSystem::~NavigationSystem() = default;

void NavigationSystem::setSettings(const NavigationSettings& settings) {
    Impl& d = *impl_;
    NavigationSettings next = settings;
    next.cell_size = std::max(next.cell_size, 0.02f);
    next.cell_height = std::max(next.cell_height, 0.01f);
    next.tile_size = std::clamp(next.tile_size, 16, 256);
    if (static_cast<int>(next.agent_types.size()) >= kMaxAgentTypes) next.agent_types.resize(kMaxAgentTypes - 1);
    const bool geometry = !d.settings.sameGeometry(next);
    const bool threads = d.settings.build_threads != next.build_threads;
    const bool agents = d.settings.max_agents != next.max_agents;
    if (geometry || agents) {
        // La rejilla, los tipos o las areas cambian: malla nueva y todo sucio
        // (con los ajustes viejos aun puestos: las capas son las de antes).
        d.resetTiles();
        d.freeMesh();
        d.tiles.clear();
        d.active_tiles.clear();
        d.volumes_signature = 0;
        d.volumes.clear();
        d.volume_hashes.clear();
        d.dirty_queue.clear();
        d.dirty_set.clear();
        // Sus areas se resuelven otra vez con la tabla nueva.
        d.modifiers.clear();
        d.links.clear();
        d.link_ids.clear();
        for (auto& [handle, src] : d.sources) src.bucket_tile = 0.0f;
    }
    d.settings = next;
    if (threads) {
        d.stopWorkers();
        for (auto& [key, tile] : d.tiles) tile.in_flight = false;
        d.startWorkers();
        d.resetTiles();
    }
    d.ensureLayers();
    d.applyCosts();
}

const NavigationSettings& NavigationSystem::settings() const { return impl_->settings; }
void NavigationSystem::setMeshProvider(MeshProvider provider) { impl_->mesh_provider = std::move(provider); }
void NavigationSystem::setTerrainProvider(TerrainProvider provider) { impl_->terrain_provider = std::move(provider); }
void NavigationSystem::setPhysics(physics::PhysicsSystem* physics) { impl_->physics = physics; }

void NavigationSystem::update(ecs::World& world, float delta_seconds, bool simulate_agents, bool rebuild) {
    Impl& d = *impl_;
    if (d.world != &world) {
        d.world = &world;
    }
    // Otra escena (World::sceneGeneration): la malla de la anterior fuera
    // antes de escanear (red de seguridad si quien cambio no llamo a clear).
    if (world.sceneGeneration() != d.scene_generation) {
        if (d.scene_generation != 0) clear();
        d.scene_generation = world.sceneGeneration();
    }
    d.time += delta_seconds;
    // Sin generacion en tiempo real: solo la primera vez (malla vacia).
    const bool scan = rebuild || d.built_once == 0 || d.layers.front()->navmesh == nullptr;
    // Sin ningun Nav Mesh Bounds no hay baldosas que construir: escanear las
    // fuentes (todos los colliders de la escena, miles en una ciudad) era
    // ~1.3 ms por frame para nada, porque sin malla se escaneaba cada frame.
    if (scan) d.scanVolumes(world);
    if (scan && !d.active_tiles.empty()) {
        d.scanModifiers(world);
        d.scanLinks(world);
        d.scanSources(world, delta_seconds);
        if (d.dirty_all) {
            d.dirty_all = false;
            for (const TileKey key : d.active_tiles) d.markTile(key);
        }
    }
    d.collect();
    d.dispatch();
    if (simulate_agents) d.updateAgents(world, delta_seconds);
}

void NavigationSystem::waitForBuild(ecs::World& world, float timeout_seconds) {
    Impl& d = *impl_;
    const auto start = std::chrono::steady_clock::now();
    update(world, 0.0f, false);
    while (!d.dirty_queue.empty() || d.in_flight > 0) {
        if (std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count() > timeout_seconds) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        d.collect();
        d.dispatch();
    }
}

void NavigationSystem::rebuildAll() {
    Impl& d = *impl_;
    forgetBaked();
    d.resetTiles();
    for (auto& [handle, src] : d.sources) src.signature = 0;  // se recalcula su geometria
}

void NavigationSystem::clear() {
    Impl& d = *impl_;
    d.resetTiles();
    d.dirty_all = false;
    d.freeMesh();
    d.agents.clear();
    d.sources.clear();
    d.modifiers.clear();
    d.links.clear();
    d.link_ids.clear();
    d.volumes.clear();
    d.volume_hashes.clear();
    d.volumes_signature = 0;
    d.active_tiles.clear();
    d.tiles.clear();
    d.dirty_queue.clear();
    d.dirty_set.clear();
    d.built_once = 0;
    d.link_events.clear();
    for (auto& layer : d.layers) {
        layer->debug_dirty = true;
        d.rebuildDebug(*layer);
    }
}

void NavigationSystem::resetAgents() {
    Impl& d = *impl_;
    for (auto& [handle, agent] : d.agents) {
        if (agent.move.active) d.pushLinkEvent(false, handle, agent.move);
        agent.move = Impl::LinkMove{};
    }
    d.agents.clear();
    // Multitudes nuevas: sin huecos aparcados ni animaciones de enlace a medias.
    d.resetCrowds();
}

bool NavigationSystem::ready() const { return ready(0); }

bool NavigationSystem::ready(int agent_type) const {
    const Impl::Layer* L = impl_->layerPtr(agent_type);
    if (L == nullptr) return false;
    for (const auto& [key, tile] : L->tiles) {
        if (tile.has_data) return true;
    }
    return false;
}

bool NavigationSystem::building() const { return !impl_->dirty_queue.empty() || impl_->in_flight > 0; }

NavStats NavigationSystem::stats() const {
    NavStats s = impl_->layerStats(0);
    s.agents = static_cast<int>(impl_->agents.size());
    return s;
}

NavStats NavigationSystem::stats(int agent_type) const { return impl_->layerStats(agent_type); }

const NavDebugMesh& NavigationSystem::debugMesh() const { return debugMesh(0); }

const NavDebugMesh& NavigationSystem::debugMesh(int agent_type) const {
    Impl::Layer* L = impl_->layerPtr(agent_type);
    if (L == nullptr) L = impl_->layers.front().get();
    impl_->rebuildDebug(*L);
    return L->debug;
}

bool NavigationSystem::findPath(const Vec3& from, const Vec3& to, std::vector<Vec3>& path, bool* partial) const {
    const Impl::Layer& L = *impl_->layers.front();
    return impl_->findPath(L, L.filter, from, to, path, partial);
}

bool NavigationSystem::projectPoint(const Vec3& point, Vec3& result, float extent) const {
    const Impl::Layer& L = *impl_->layers.front();
    return impl_->projectPoint(L, L.filter, point, result, extent);
}

bool NavigationSystem::randomPoint(const Vec3& center, float radius, Vec3& result) const {
    const Impl::Layer& L = *impl_->layers.front();
    return impl_->randomPoint(L, L.filter, center, radius, result);
}

bool NavigationSystem::raycast(const Vec3& from, const Vec3& to, Vec3* hit) const {
    const Impl::Layer& L = *impl_->layers.front();
    return impl_->raycast(L, L.filter, from, to, hit);
}

bool NavigationSystem::findPath(const Vec3& from, const Vec3& to, std::vector<Vec3>& path, const NavFilter& filter,
                                bool* partial) const {
    const dtQueryFilter f = impl_->makeFilter(filter);
    return impl_->findPath(impl_->layerFor(filter), f, from, to, path, partial);
}

bool NavigationSystem::projectPoint(const Vec3& point, Vec3& result, float extent, const NavFilter& filter) const {
    const dtQueryFilter f = impl_->makeFilter(filter);
    return impl_->projectPoint(impl_->layerFor(filter), f, point, result, extent);
}

bool NavigationSystem::randomPoint(const Vec3& center, float radius, Vec3& result, const NavFilter& filter) const {
    const dtQueryFilter f = impl_->makeFilter(filter);
    return impl_->randomPoint(impl_->layerFor(filter), f, center, radius, result);
}

bool NavigationSystem::raycast(const Vec3& from, const Vec3& to, Vec3* hit, const NavFilter& filter) const {
    const dtQueryFilter f = impl_->makeFilter(filter);
    return impl_->raycast(impl_->layerFor(filter), f, from, to, hit);
}

bool NavigationSystem::moveTo(ecs::Entity agent_entity, const Vec3& target) {
    Impl& d = *impl_;
    if (!agent_entity.valid() || !agent_entity.has<NavAgent>()) return false;
    Impl::Agent& agent = d.agents[agent_entity.handle()];
    agent.has_target = true;
    agent.target = d.toNav(target);
    agent.target_sent = false;
    Impl::Layer* L = d.layerPtr(agent.layer);
    if (L != nullptr && L->crowd != nullptr && agent.index >= 0) {
        d.sendTarget(agent);
        return agent.has_target;
    }
    // Sin malla todavia: se manda en cuanto el agente entre en la multitud.
    const int layer = d.layerOf(agent_entity.get<NavAgent>());
    L = d.layerPtr(layer);
    if (L != nullptr && L->query != nullptr && ready(layer) && !building()) {
        dtPolyRef ref = 0;
        float pos[3];
        return d.nearest(*L, d.toNav(target), ref, pos);
    }
    return true;
}

void NavigationSystem::stop(ecs::Entity agent_entity) {
    Impl& d = *impl_;
    const auto it = d.agents.find(agent_entity.handle());
    if (it == d.agents.end()) return;
    it->second.has_target = false;
    Impl::Layer* L = d.layerPtr(it->second.layer);
    if (L != nullptr && L->crowd != nullptr && it->second.index >= 0) L->crowd->resetMoveTarget(it->second.index);
}

bool NavigationSystem::isMoving(ecs::Entity agent_entity) const {
    const auto it = impl_->agents.find(agent_entity.handle());
    return it != impl_->agents.end() && it->second.has_target;
}

float NavigationSystem::remainingDistance(ecs::Entity agent_entity) const {
    const auto it = impl_->agents.find(agent_entity.handle());
    if (it == impl_->agents.end() || !it->second.has_target) return 0.0f;
    const std::vector<Vec3> corners = impl_->cornersOf(it->second, 64);
    if (corners.size() < 2) return core::length(impl_->fromNav(it->second.target) - agent_entity.worldPosition());
    float total = 0.0f;
    for (std::size_t i = 1; i < corners.size(); ++i) total += core::length(corners[i] - corners[i - 1]);
    return total;
}

Vec3 NavigationSystem::agentVelocity(ecs::Entity agent_entity) const {
    const Impl& d = *impl_;
    const auto it = d.agents.find(agent_entity.handle());
    if (it == d.agents.end() || it->second.index < 0) return Vec3{};
    const Impl::Layer* L = d.layerPtr(it->second.layer);
    if (L == nullptr || L->crowd == nullptr) return Vec3{};
    const dtCrowdAgent* ag = L->crowd->getAgent(it->second.index);
    return ag != nullptr && ag->active ? Vec3{ag->vel[0], ag->vel[1], ag->vel[2]} : Vec3{};
}

std::vector<Vec3> NavigationSystem::agentPath(ecs::Entity agent_entity) const {
    const auto it = impl_->agents.find(agent_entity.handle());
    if (it == impl_->agents.end() || !it->second.has_target) return {};
    std::vector<Vec3> corners = impl_->cornersOf(it->second, 64);
    for (Vec3& c : corners) c = impl_->fromNav(c);
    return corners;
}

void NavigationSystem::shiftOrigin(const Vec3& offset) {
    // La malla y los agentes siguen en espacio nav: solo cambia la conversion.
    impl_->nav_offset = impl_->nav_offset + offset;
}

Vec3 NavigationSystem::navToLocal() const { return Vec3{} - impl_->nav_offset; }

// --- Malla horneada ---------------------------------------------------------------

bool NavigationSystem::loadBaked(const std::filesystem::path& file, std::string* error) {
    Impl& d = *impl_;
    forgetBaked();
    NavBakeData data;
    if (!readNavMeshFile(file, data, error)) return false;
    // Origen flotante: las baldosas estan en el espacio nav del horneado
    // (nav_offset entra en su hash). Con la navegacion vacia (recien abierta
    // la escena) ese espacio se puede elegir: se toma el del horneado. Si no,
    // CramionPlayer (que no desplaza la navegacion al cargar una escena) no
    // reutilizaba ninguna baldosa despues de moverse el origen en la escena
    // anterior, ni en una escena guardada lejos del 0.
    if (d.navSpaceEmpty()) {
        const nlohmann::json info = nlohmann::json::parse(data.info, nullptr, false);
        const auto offset = info.is_object() ? info.find("nav_offset") : info.end();
        if (offset != info.end() && offset->is_array() && offset->size() == 3 && (*offset)[0].is_number() &&
            (*offset)[1].is_number() && (*offset)[2].is_number()) {
            const Vec3 o{(*offset)[0].get<float>(), (*offset)[1].get<float>(), (*offset)[2].get<float>()};
            if (std::isfinite(o.x) && std::isfinite(o.y) && std::isfinite(o.z)) d.nav_offset = o;
        }
    }
    d.bake_status.loaded = true;
    d.bake_status.file_tiles = static_cast<int>(data.tiles.size());
    d.bake_status.inputs_hash = data.inputs_hash;
    d.bake_status.file = pathText(file);
    for (NavBakeTile& t : data.tiles) {
        const std::uint64_t key = data.layers[t.layer].key;
        d.baked[key][tileKey(t.x, t.z)].push_back(std::move(t));
    }
    return true;
}

bool NavigationSystem::saveBaked(const std::filesystem::path& file, NavBakeReport* report, std::string* error) {
    Impl& d = *impl_;
    if (d.layers.empty() || d.layers.front()->navmesh == nullptr || d.active_tiles.empty()) {
        if (error != nullptr) *error = "no hay malla que hornear (hace falta un volumen de NavMesh con colliders dentro)";
        return false;
    }
    NavBakeData data;
    nlohmann::json types = nlohmann::json::array();
    for (const auto& layer : d.layers) {
        NavBakeLayer l;
        l.name = layer->name;
        l.key = layer->key;
        l.geometry = Impl::settingsHash(layer->settings);
        l.radius = layer->settings.agent_radius;
        l.height = layer->settings.agent_height;
        l.max_step_height = layer->settings.max_step_height;
        l.max_slope = layer->settings.max_slope;
        data.layers.push_back(std::move(l));
        types.push_back(layer->name);
    }
    std::uint64_t total = 0;
    int skipped = 0;
    for (const TileKey key : d.active_tiles) {
        const auto state = d.tiles.find(key);
        if (d.dirty_set.contains(key) || state == d.tiles.end() || state->second.in_flight) {
            ++skipped;  // a medio generar: no entra (waitForBuild antes)
            continue;
        }
        Aabb column, area;
        float bmin[3], bmax[3];
        if (!d.tileBox(key, column, area, bmin, bmax, nullptr)) continue;
        const std::uint64_t inputs = d.tileInputs(key, area, column);
        for (std::size_t i = 0; i < d.layers.size(); ++i) {
            const Impl::Layer& L = *d.layers[i];
            const auto it = L.tiles.find(key);
            if (it == L.tiles.end() || !it->second.built) continue;
            NavBakeTile t;
            t.layer = static_cast<std::uint32_t>(i);
            t.x = tileX(key);
            t.z = tileZ(key);
            t.hash = Impl::layerTileHash(L, inputs);
            if (it->second.has_data) {
                const dtMeshTile* tile = static_cast<const dtNavMesh*>(L.navmesh)->getTileAt(t.x, t.z, 0);
                if (tile == nullptr || tile->header == nullptr || tile->data == nullptr) continue;
                t.data.assign(tile->data, tile->data + tile->dataSize);
                pristineTileData(t.data);
                t.raw_size = static_cast<std::uint32_t>(tile->dataSize);
            }
            total += mix64(t.hash);
            data.tiles.push_back(std::move(t));
        }
    }
    // Lo horneado antes fuera de los volumenes de ahora (World Partition: lo
    // que no esta cargado) se conserva; lo de los tipos que ya no existen, no.
    int kept = 0;
    for (const auto& [layer_key, by_tile] : d.baked) {
        int index = -1;
        for (std::size_t i = 0; i < d.layers.size(); ++i) {
            if (d.layers[i]->key == layer_key) index = static_cast<int>(i);
        }
        if (index < 0) continue;
        for (const auto& [key, variants] : by_tile) {
            if (d.active_tiles.contains(key)) continue;
            for (const NavBakeTile& v : variants) {
                NavBakeTile copy = v;
                copy.layer = static_cast<std::uint32_t>(index);
                copy.data.clear();
                total += mix64(copy.hash);
                data.tiles.push_back(std::move(copy));
                ++kept;
            }
        }
    }
    data.inputs_hash = total;
    data.info = nlohmann::json{{"formato", kNavMeshFileVersion},
                               {"baldosas", data.tiles.size()},
                               {"conservadas", kept},
                               {"tipos", types},
                               {"tile_size", d.settings.tile_size},
                               {"cell_size", d.settings.cell_size},
                               {"nav_offset", {d.nav_offset.x, d.nav_offset.y, d.nav_offset.z}}}
                    .dump();
    std::size_t bytes = 0;
    if (!writeNavMeshFile(file, data, error, &bytes)) return false;
    if (skipped > 0) {
        std::cerr << "[Navegacion] Horneado: " << skipped << " baldosas a medio generar no entraron\n";
    }
    // Lo guardado pasa a ser la malla horneada leida.
    loadBaked(file, nullptr);
    if (report != nullptr) {
        report->tiles = static_cast<int>(data.tiles.size());
        report->agent_types = static_cast<int>(d.layers.size());
        report->bytes = bytes;
        report->inputs_hash = total;
        report->file = pathText(file);
    }
    return true;
}

void NavigationSystem::forgetBaked() {
    impl_->baked.clear();
    impl_->bake_status = NavBakeStatus{};
}

NavBakeStatus NavigationSystem::bakeStatus() const { return impl_->bake_status; }

// --- Tipos de agente, areas y enlaces ------------------------------------------------

int NavigationSystem::agentTypeCount() const { return static_cast<int>(impl_->layers.size()); }

void NavigationSystem::setAreaCost(int area, float cost) {
    if (area < 0 || area >= kNavAreaCount) return;
    impl_->runtime_costs[static_cast<std::size_t>(area)] = cost;
    impl_->applyCosts();
}

float NavigationSystem::areaCost(int area) const {
    if (area < 0 || area >= kNavAreaCount) return 1.0f;
    return impl_->baseCost(area);
}

void NavigationSystem::resetAreaCosts() {
    impl_->runtime_costs.fill(-1.0f);
    impl_->applyCosts();
}

int NavigationSystem::agentType(ecs::Entity agent) const {
    const auto it = impl_->agents.find(agent.handle());
    if (it != impl_->agents.end()) return it->second.layer;
    if (agent.valid() && agent.has<NavAgent>()) return impl_->layerOf(agent.get<NavAgent>());
    return 0;
}

bool NavigationSystem::onLink(ecs::Entity agent) const {
    const auto it = impl_->agents.find(agent.handle());
    return it != impl_->agents.end() && it->second.move.active;
}

std::vector<NavLinkEvent> NavigationSystem::takeLinkEvents() {
    std::vector<NavLinkEvent> out;
    out.swap(impl_->link_events);
    return out;
}

bool loadSceneNavMesh(NavigationSystem& nav, const std::filesystem::path& scene_file, std::string* error) {
    std::error_code ec;
    const std::filesystem::path file = scene_file.empty() ? std::filesystem::path() : navMeshFile(scene_file);
    if (file.empty() || !vfs::exists(file, ec)) {
        nav.forgetBaked();
        return true;
    }
    return nav.loadBaked(file, error);
}

}  // namespace cramion::navigation
