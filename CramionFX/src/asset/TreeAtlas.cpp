#include "CramionFX/asset/TreeAtlas.h"

#include "CramionFX/core/Vfs.h"

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <thread>

namespace cramion::asset {
namespace {

struct Blob {
    std::uint32_t offset = 0;
    std::uint32_t packed = 0;
    std::uint32_t bytes = 0;
};
struct Entry {
    char name[16];
    Blob color;
    Blob normal;
};
static_assert(sizeof(Entry) == 40);

// Que corteza y que hojas lleva cada especie (algunas las comparten).
struct Names {
    const char* bark;
    const char* leaf;
};
Names namesOf(TreeKind kind) {
    switch (kind) {
        case TreeKind::Pine: return {"c_pino", "h_pino"};
        case TreeKind::Fir: return {"c_abeto", "h_abeto"};
        case TreeKind::Oak: return {"c_roble", "h_roble"};
        case TreeKind::Birch: return {"c_abedul", "h_abedul"};
        case TreeKind::Palm: return {"c_palmera", "h_palmera"};
        case TreeKind::Willow: return {"c_sauce", "h_sauce"};
        case TreeKind::HolmOak: return {"c_encina", "h_encina"};
        case TreeKind::Olive: return {"c_olivo", "h_olivo"};
        case TreeKind::Poplar: return {"c_chopo", "h_chopo"};
        case TreeKind::Cypress: return {"c_cedro", "h_cipres"};
        case TreeKind::StonePine: return {"c_pino", "h_pino"};
        case TreeKind::Dead: return {"c_cedro", "c_roble"};  // la madera y la corteza que le queda
    }
    return {"c_roble", "h_roble"};
}

bool fail(std::string* error, const char* why) {
    if (error != nullptr) *error = why;
    return false;
}

}  // namespace

bool readTreeAtlas(const std::filesystem::path& file, std::span<const TreeKind> kinds, TreeAtlasLayers& out,
                   std::string* error) {
    vfs::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return fail(error, "no se puede abrir");
    const auto length = static_cast<std::uint64_t>(in.tellg());
    in.seekg(0);
    struct Header {
        char magic[8];
        std::uint32_t size;
        std::uint32_t mips;
        std::uint32_t layers;
    } header{};
    static_assert(sizeof(Header) == 20);
    in.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!in || std::memcmp(header.magic, "CRARBOL1", 8) != 0) return fail(error, "no es un archivo de arboles");
    if (header.size < 4 || header.size > 8192 || (header.size & (header.size - 1)) != 0 || header.layers == 0 || header.layers > 256) {
        return fail(error, "cabecera rara");
    }
    // Lo que mide cada mip en BC7 (16 bytes cada 4 x 4).
    std::vector<std::size_t> level_bytes;
    std::size_t whole = 0;
    for (std::uint32_t s = header.size; level_bytes.size() < header.mips; s = std::max(s / 2, 1u)) {
        const std::size_t blocks = (static_cast<std::size_t>(s) + 3) / 4;
        level_bytes.push_back(blocks * blocks * 16);
        whole += level_bytes.back();
        if (s == 1) break;
    }
    if (level_bytes.empty() || level_bytes.size() != header.mips) return fail(error, "mips de mas");
    std::vector<Entry> entries(header.layers);
    in.read(reinterpret_cast<char*>(entries.data()), static_cast<std::streamsize>(entries.size() * sizeof(Entry)));
    if (!in) return fail(error, "esta cortado");

    struct Job {
        std::vector<char> packed;
        std::vector<std::vector<std::uint8_t>>* levels = nullptr;
    };
    std::vector<Job> jobs;
    out = TreeAtlasLayers{};
    out.size = header.size;
    out.mips = header.mips;
    out.albedo.resize(kinds.size() * kTreeLayersPerSpecies);
    out.normal.resize(kinds.size() * kTreeLayersPerSpecies);
    for (std::size_t k = 0; k < kinds.size(); ++k) {
        const Names names = namesOf(kinds[k]);
        const std::array<const char*, 2> wanted = {names.bark, names.leaf};
        for (std::size_t w = 0; w < wanted.size(); ++w) {
            const auto found = std::find_if(entries.begin(), entries.end(),
                                            [&](const Entry& e) { return std::strncmp(e.name, wanted[w], sizeof(e.name)) == 0; });
            if (found == entries.end()) return fail(error, "falta una especie");
            const std::size_t layer = k * kTreeLayersPerSpecies + w;
            for (const auto& [blob, levels] : {std::pair{&found->color, &out.albedo[layer]}, std::pair{&found->normal, &out.normal[layer]}}) {
                if (blob->bytes != whole || blob->packed == 0 || static_cast<std::uint64_t>(blob->offset) + blob->packed > length) {
                    return fail(error, "esta cortado");
                }
                Job job;
                job.levels = levels;
                job.packed.resize(blob->packed);
                in.seekg(static_cast<std::streamoff>(blob->offset));
                in.read(job.packed.data(), static_cast<std::streamsize>(job.packed.size()));
                if (!in) return fail(error, "esta cortado");
                jobs.push_back(std::move(job));
            }
        }
    }
    // Descomprimir (1,4 MB cada uno), repartido.
    std::atomic<std::size_t> next{0};
    std::atomic<bool> good{true};
    const auto work = [&] {
        for (std::size_t i = next.fetch_add(1); i < jobs.size() && good.load(); i = next.fetch_add(1)) {
            std::vector<char> plain(whole);
            const int got = stbi_zlib_decode_buffer(plain.data(), static_cast<int>(plain.size()), jobs[i].packed.data(),
                                                    static_cast<int>(jobs[i].packed.size()));
            if (got != static_cast<int>(whole)) {
                good.store(false);
                return;
            }
            std::size_t at = 0;
            for (const std::size_t bytes : level_bytes) {
                const auto* from = reinterpret_cast<const std::uint8_t*>(plain.data()) + at;
                jobs[i].levels->emplace_back(from, from + bytes);
                at += bytes;
            }
        }
    };
    std::vector<std::thread> helpers;
    const std::size_t extra = std::min<std::size_t>(3, std::max(std::thread::hardware_concurrency() / 4, 1u));
    for (std::size_t i = 0; i < extra; ++i) helpers.emplace_back(work);
    work();
    for (std::thread& t : helpers) t.join();
    return good.load() ? true : fail(error, "datos rotos");
}

}  // namespace cramion::asset
