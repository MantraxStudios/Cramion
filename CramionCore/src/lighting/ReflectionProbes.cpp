#include "CramionCore/lighting/ReflectionProbes.h"
#include <CramionFX/core/Vfs.h>

#include <CramionFX/scene/Scene.h>
#include <CramionFX/vk/VulkanRenderer.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <system_error>

#include <zstd.h>

namespace cramion::lighting {
namespace {

constexpr char kMagic[4] = {'C', 'R', 'R', 'F'};
// Tope de lo que se acepta al leer (un archivo danado no pide gigas).
constexpr std::uint32_t kMaxCubesInFile = 4096;
constexpr std::uint32_t kMaxCubeSize = 1024;
// v2: como van los halfs de cada cubo.
constexpr std::uint32_t kCodecRaw = 0;
// Cada half menos el del mismo canal del texel anterior (16 bits, con vuelta),
// en dos planos (todos los bytes bajos y luego todos los altos) y zstd. En lo
// suave (los mips prefiltrados, paredes lisas, el alfa a 0) las diferencias
// son casi cero y los planos se comprimen mucho mejor que los halfs tal cual.
constexpr std::uint32_t kCodecZstdDeltaPlanes = 1;
constexpr std::size_t kTexelHalfs = 4;  // RGBA16F
constexpr int kZstdLevel = 9;

// Los halfs con su diferencia y en planos, comprimidos con zstd. false si
// zstd falla (se guarda sin comprimir).
bool packHalfs(const std::vector<std::uint16_t>& texels, std::vector<char>& out) {
    const std::size_t n = texels.size();
    std::vector<unsigned char> planes(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint16_t previous = i >= kTexelHalfs ? texels[i - kTexelHalfs] : std::uint16_t{0};
        const auto delta = static_cast<std::uint16_t>(texels[i] - previous);
        planes[i] = static_cast<unsigned char>(delta & 0xFFu);
        planes[n + i] = static_cast<unsigned char>(delta >> 8);
    }
    out.resize(ZSTD_compressBound(planes.size()));
    const std::size_t size = ZSTD_compress(out.data(), out.size(), planes.data(), planes.size(), kZstdLevel);
    if (ZSTD_isError(size)) return false;
    out.resize(size);
    return true;
}

// Al reves: `texels` ya tiene su tamano. false si no cuadra (archivo danado).
bool unpackHalfs(const std::vector<char>& packed, std::vector<std::uint16_t>& texels) {
    const std::size_t n = texels.size();
    const unsigned long long declared = ZSTD_getFrameContentSize(packed.data(), packed.size());
    if (declared == ZSTD_CONTENTSIZE_ERROR || declared == ZSTD_CONTENTSIZE_UNKNOWN || declared != n * 2) return false;
    std::vector<unsigned char> planes(n * 2);
    const std::size_t got = ZSTD_decompress(planes.data(), planes.size(), packed.data(), packed.size());
    if (ZSTD_isError(got) || got != planes.size()) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const auto delta = static_cast<std::uint16_t>(planes[i] | (static_cast<std::uint16_t>(planes[n + i]) << 8));
        const std::uint16_t previous = i >= kTexelHalfs ? texels[i - kTexelHalfs] : std::uint16_t{0};
        texels[i] = static_cast<std::uint16_t>(delta + previous);
    }
    return true;
}

std::uint64_t fnv1a(const std::uint16_t* data, std::size_t count) {
    std::uint64_t hash = 1469598103934665603ull;
    const auto* bytes = reinterpret_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < count * sizeof(std::uint16_t); ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

template <typename T>
void put(std::ofstream& out, const T& value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <typename T>
bool get(vfs::ifstream& in, T& value) {
    in.read(reinterpret_cast<char*>(&value), sizeof(T));
    return static_cast<bool>(in);
}

core::Vec3 boxSize(const ReflectionProbeBox& probe) {
    return core::Vec3{std::max(std::fabs(probe.size.x), 0.1f), std::max(std::fabs(probe.size.y), 0.1f),
                      std::max(std::fabs(probe.size.z), 0.1f)};
}

}  // namespace

// --- Componente ------------------------------------------------------------------------

void ReflectionProbeBox::reflect(ecs::PropertyVisitor& v) {
    v.field({"size", "Tamaño", "Caja de influencia y de proyeccion, centrada en el objeto (m, sin giro)"}, size,
            ecs::Vec3Kind::Scale);
    v.field({"blend_distance", "Fundido", "Metros hacia dentro desde el borde de la caja en que la sonda entra poco a poco"},
            blend_distance, ecs::FloatRange{0.0f, 20.0f, 0.05f, "%.2f m"});
    v.field({"priority", "Prioridad", "Donde se solapan, manda la de mas prioridad (a igual prioridad, la caja mas pequena)"},
            priority, -100, 100);
    v.field({"intensity", "Intensidad", "Multiplica el reflejo de la sonda"}, intensity,
            ecs::FloatRange{0.0f, 4.0f, 0.01f, "%.2f"});
    v.field({"box_projection", "Proyeccion de caja",
             "Corrige el reflejo con las paredes de la caja (interiores); apagado, como un cielo lejano"},
            box_projection);
    v.layerMask({"culling_mask", "Culling Mask",
                 "Capas de render que ve al hornearse (todas por defecto; con otras que la camara, el horneado dibuja "
                 "el escenario por la CPU)"},
                culling_mask);
}

void registerReflectionProbeComponent() {
    ecs::ComponentRegistry& registry = ecs::ComponentRegistry::instance();
    if (registry.find("ReflectionProbeBox") == nullptr) {
        registry.registerComponent<ReflectionProbeBox>("ReflectionProbeBox", "Reflection Probe", "Iluminacion");
    }
}

gfx::PlacedProbeId placedProbeId(const Uuid& id) { return gfx::PlacedProbeId{id.high, id.low}; }

gfx::PlacedReflectionProbe placedProbeOf(const ReflectionProbeBox& probe, const Uuid& id, const core::Vec3& position) {
    gfx::PlacedReflectionProbe out;
    out.id = placedProbeId(id);
    out.position = position;
    const core::Vec3 half = boxSize(probe) * 0.5f;
    out.box_min = position - half;
    out.box_max = position + half;
    out.blend_distance = std::max(probe.blend_distance, 0.0f);
    out.intensity = std::max(probe.intensity, 0.0f);
    out.priority = probe.priority;
    out.box_projection = probe.box_projection;
    return out;
}

// --- Archivo ---------------------------------------------------------------------------

std::filesystem::path reflectionProbesFile(const std::filesystem::path& scene_file) {
    std::filesystem::path p = scene_file;
    p.replace_extension(kReflectionProbesExtension);
    return p;
}

bool saveReflectionProbes(const std::filesystem::path& file, const std::vector<gfx::BakedReflectionCube>& cubes,
                          std::string* error, bool compress) {
    std::vector<const gfx::BakedReflectionCube*> valid;
    for (const gfx::BakedReflectionCube& cube : cubes) {
        if (cube.id.valid() && gfx::bakedCubeValid(cube)) valid.push_back(&cube);
    }
    std::error_code ec;
    if (valid.empty()) {
        std::filesystem::remove(file, ec);
        return true;
    }
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error) *error = "no se pudo escribir " + file.string();
            return false;
        }
        out.write(kMagic, 4);
        put(out, kReflectionProbesVersion);
        put(out, static_cast<std::uint32_t>(valid.size()));
        put(out, std::uint32_t{0});
        std::vector<char> packed;
        for (const gfx::BakedReflectionCube* cube : valid) {
            put(out, cube->id.high);
            put(out, cube->id.low);
            put(out, cube->position.x);
            put(out, cube->position.y);
            put(out, cube->position.z);
            put(out, cube->size);
            put(out, cube->mips);
            put(out, static_cast<std::uint64_t>(cube->texels.size()));
            put(out, fnv1a(cube->texels.data(), cube->texels.size()));
            // v2: como se guardan los halfs y cuantos bytes ocupan.
            // (Si comprimido no ocupa menos, tal cual.)
            std::uint32_t codec = kCodecRaw;
            if (compress && packHalfs(cube->texels, packed) &&
                packed.size() < cube->texels.size() * sizeof(std::uint16_t)) {
                codec = kCodecZstdDeltaPlanes;
            }
            put(out, codec);
            if (codec == kCodecZstdDeltaPlanes) {
                put(out, static_cast<std::uint64_t>(packed.size()));
                out.write(packed.data(), static_cast<std::streamsize>(packed.size()));
            } else {
                put(out, static_cast<std::uint64_t>(cube->texels.size() * sizeof(std::uint16_t)));
                out.write(reinterpret_cast<const char*>(cube->texels.data()),
                          static_cast<std::streamsize>(cube->texels.size() * sizeof(std::uint16_t)));
            }
        }
        if (!out) {
            if (error) *error = "no se pudo escribir " + file.string();
            out.close();
            std::filesystem::remove(temporary, ec);
            return false;
        }
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) {
        if (error) *error = ec.message();
        std::filesystem::remove(temporary, ec);
        return false;
    }
    return true;
}

bool loadReflectionProbes(const std::filesystem::path& file, std::vector<gfx::BakedReflectionCube>& cubes,
                          std::string* error) {
    cubes.clear();
    const auto damaged = [&] {
        if (error) *error = "archivo de sondas de reflexion danado: " + file.string();
        cubes.clear();
        return false;
    };
    vfs::ifstream in(file, std::ios::binary);
    if (!in) {
        if (error) *error = "no existe " + file.string();
        return false;
    }
    char magic[4] = {};
    in.read(magic, 4);
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    std::uint32_t reserved = 0;
    if (!in || std::memcmp(magic, kMagic, 4) != 0 || !get(in, version) || !get(in, count) || !get(in, reserved)) {
        return damaged();
    }
    if (version < 1 || version > kReflectionProbesVersion || count > kMaxCubesInFile) return damaged();
    std::error_code ec;
    const std::uint64_t file_size = vfs::file_size(file, ec);
    if (ec) return damaged();
    cubes.reserve(count);
    std::vector<char> packed;
    for (std::uint32_t i = 0; i < count; ++i) {
        gfx::BakedReflectionCube cube;
        std::uint64_t texel_count = 0;
        std::uint64_t hash = 0;
        if (!get(in, cube.id.high) || !get(in, cube.id.low) || !get(in, cube.position.x) || !get(in, cube.position.y) ||
            !get(in, cube.position.z) || !get(in, cube.size) || !get(in, cube.mips) || !get(in, texel_count) ||
            !get(in, hash)) {
            return damaged();
        }
        if (cube.size == 0 || cube.size > kMaxCubeSize || cube.mips == 0 || cube.mips > 16 ||
            texel_count != gfx::bakedCubeTexelCount(cube.size, cube.mips)) {
            return damaged();
        }
        // v1: los halfs tal cual. v2: codec y bytes guardados.
        std::uint32_t codec = kCodecRaw;
        std::uint64_t stored = texel_count * sizeof(std::uint16_t);
        if (version >= 2 && (!get(in, codec) || !get(in, stored))) return damaged();
        if (codec != kCodecRaw && codec != kCodecZstdDeltaPlanes) return damaged();
        if (codec == kCodecRaw && stored != texel_count * sizeof(std::uint16_t)) return damaged();
        // Que quepa en lo que queda del archivo antes de reservar (sin sumar:
        // un tamano absurdo daria la vuelta).
        const auto position = static_cast<std::uint64_t>(in.tellg());
        if (stored > file_size || position > file_size - stored) return damaged();
        cube.texels.resize(static_cast<std::size_t>(texel_count));
        if (codec == kCodecRaw) {
            in.read(reinterpret_cast<char*>(cube.texels.data()), static_cast<std::streamsize>(stored));
            if (!in) return damaged();
        } else {
            packed.resize(static_cast<std::size_t>(stored));
            in.read(packed.data(), static_cast<std::streamsize>(stored));
            if (!in || !unpackHalfs(packed, cube.texels)) return damaged();
        }
        if (fnv1a(cube.texels.data(), cube.texels.size()) != hash) return damaged();
        cubes.push_back(std::move(cube));
    }
    return true;
}

// --- Con el renderizador -------------------------------------------------------------------

void syncReflectionProbes(ecs::World& world, gfx::VulkanRenderer& renderer) {
    std::vector<gfx::PlacedReflectionProbe> probes;
    for (const entt::entity h : world.registry().view<ReflectionProbeBox>()) {
        const ecs::Entity e = world.wrap(h);
        if (!e.activeInHierarchy()) continue;
        probes.push_back(placedProbeOf(e.get<ReflectionProbeBox>(), e.uuid(), e.worldPosition()));
    }
    renderer.setPlacedReflectionProbes(std::move(probes));
}

void loadSceneReflectionProbes(const std::filesystem::path& scene_file, gfx::VulkanRenderer& renderer) {
    std::vector<gfx::BakedReflectionCube> cubes;
    if (!scene_file.empty()) {
        const std::filesystem::path file = reflectionProbesFile(scene_file);
        std::error_code ec;
        std::string error;
        if (vfs::exists(file, ec) && !loadReflectionProbes(file, cubes, &error)) {
            std::cerr << "[Iluminacion] " << error << "\n";
            cubes.clear();
        }
    }
    // Sin sondas antes y sin sondas ahora: nada que subir (ni esperar a la GPU).
    if (cubes.empty() && renderer.bakedReflectionCubes().empty()) return;
    renderer.setBakedReflectionCubes(std::move(cubes));
}

std::vector<gfx::BakedReflectionCube> mergeBakedReflectionCubes(const std::vector<gfx::BakedReflectionCube>& previous,
                                                                const std::vector<gfx::PlacedProbeId>& present,
                                                                std::vector<gfx::BakedReflectionCube> baked,
                                                                bool prune) {
    const auto same_id = [](std::vector<gfx::BakedReflectionCube>& list, const gfx::PlacedProbeId& id) {
        return std::find_if(list.begin(), list.end(), [&](const gfx::BakedReflectionCube& c) { return c.id == id; });
    };
    std::vector<gfx::BakedReflectionCube> cubes;
    std::vector<const gfx::BakedReflectionCube*> absent;
    for (const gfx::BakedReflectionCube& cube : previous) {
        if (std::find(present.begin(), present.end(), cube.id) != present.end()) {
            cubes.push_back(cube);
        } else if (!prune) {
            absent.push_back(&cube);
        }
    }
    for (gfx::BakedReflectionCube& cube : baked) {
        const auto same = same_id(cubes, cube.id);
        if (same != cubes.end()) {
            *same = std::move(cube);
        } else {
            cubes.push_back(std::move(cube));
        }
    }
    for (const gfx::BakedReflectionCube* cube : absent) {
        if (cubes.size() >= gfx::kMaxPlacedProbeCubes) break;
        if (same_id(cubes, cube->id) == cubes.end()) cubes.push_back(*cube);
    }
    return cubes;
}

ReflectionBakeReport bakeReflectionProbes(ecs::World& world, gfx::VulkanRenderer& renderer, const scene::Scene& scene,
                                          const std::filesystem::path& scene_file, const std::vector<Uuid>& only,
                                          bool save) {
    ReflectionBakeReport report;
    if (save && scene_file.empty()) {
        report.error = "guarda la escena primero: las sondas se guardan junto a ella (.crrefl)";
        return report;
    }
    if (save) report.file = reflectionProbesFile(scene_file);

    // Las sondas de la escena (las que siguen existiendo conservan su
    // horneado si no se hornean ahora).
    struct Target {
        Uuid id;
        core::Vec3 position;
        std::uint32_t culling_mask = 0xFFFFFFFFu;
    };
    std::vector<Target> targets;
    std::vector<gfx::PlacedProbeId> existing;
    for (const entt::entity h : world.registry().view<ReflectionProbeBox>()) {
        const ecs::Entity e = world.wrap(h);
        existing.push_back(placedProbeId(e.uuid()));
        if (!e.activeInHierarchy()) continue;
        ++report.total;
        if (!only.empty() && std::find(only.begin(), only.end(), e.uuid()) == only.end()) continue;
        targets.push_back(Target{e.uuid(), e.worldPosition(), e.get<ReflectionProbeBox>().culling_mask});
    }
    if (targets.empty() && only.empty() && report.total == 0) {
        report.error = "no hay ninguna Reflection Probe en la escena";
    }

    std::vector<gfx::BakedReflectionCube> baked;
    for (const Target& target : targets) {
        gfx::BakedReflectionCube cube;
        std::string error;
        if (!renderer.bakeReflectionCube(scene, target.position, cube, &error, target.culling_mask)) {
            ++report.failed;
            report.error = error;
            // Lo que impide una impide todas (modo compatible, Unlit, ningun frame dibujado...).
            break;
        }
        cube.id = placedProbeId(target.id);
        baked.push_back(std::move(cube));
        ++report.baked;
    }
    // Los cubos de las sondas que no estan en el mundo solo se quitan al
    // hornear todas y guardar (mergeBakedReflectionCubes).
    std::vector<gfx::BakedReflectionCube> cubes = mergeBakedReflectionCubes(
        renderer.bakedReflectionCubes(), existing, std::move(baked), /*prune=*/save && only.empty());
    if (cubes.size() > gfx::kMaxPlacedProbeCubes) {
        report.error = "hay mas de " + std::to_string(gfx::kMaxPlacedProbeCubes) +
                       " sondas horneadas: solo se usan las primeras";
    }
    std::string error;
    if (report.baked > 0 || cubes.size() != renderer.bakedReflectionCubes().size()) {
        if (save && !saveReflectionProbes(report.file, cubes, &error)) {
            report.error = error;
        }
        renderer.setBakedReflectionCubes(std::move(cubes));
    }
    return report;
}

const gfx::BakedReflectionCube* bakedCubeOf(const gfx::VulkanRenderer& renderer, const Uuid& id) {
    const gfx::PlacedProbeId key = placedProbeId(id);
    for (const gfx::BakedReflectionCube& cube : renderer.bakedReflectionCubes()) {
        if (cube.id == key) return &cube;
    }
    return nullptr;
}

std::vector<ReflectionProbeStatus> reflectionProbeStatus(ecs::World& world, const gfx::VulkanRenderer& renderer) {
    std::vector<ReflectionProbeStatus> out;
    for (const entt::entity h : world.registry().view<ReflectionProbeBox>()) {
        const ecs::Entity e = world.wrap(h);
        ReflectionProbeStatus status;
        status.entity = e.uuid();
        status.name = e.name();
        status.position = e.worldPosition();
        status.probe = e.get<ReflectionProbeBox>();
        status.active = e.activeInHierarchy();
        if (const gfx::BakedReflectionCube* cube = bakedCubeOf(renderer, status.entity)) {
            status.baked = true;
            status.moved_since_bake = core::length(status.position - cube->position);
        }
        out.push_back(std::move(status));
    }
    return out;
}

}  // namespace cramion::lighting
