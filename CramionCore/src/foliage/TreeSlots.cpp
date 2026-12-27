#include "CramionCore/foliage/TreeSlots.h"

#include <algorithm>

namespace cramion::foliage {

namespace {

constexpr std::uint8_t kNone = 0xFF;

// El mismo arbol salvo el numero que lleva dentro de su bosque: la semilla de cada
// especie es la del componente mas su sitio (Foliage::species).
bool sameTree(asset::TreeSpecies a, std::uint32_t seed_a, const asset::TreeSpecies& b, std::uint32_t seed_b) {
    a.seed = b.seed;
    return seed_a == seed_b && a == b;
}

}  // namespace

void TreeSlots::clear() {
    species_.clear();
    seeds_.clear();
    used_at_.clear();
    maps_.clear();
    serial_ = 0;
    restarted_ = false;
}

void TreeSlots::restart() {
    maps_.clear();
    restarted_ = true;
}

// Las especies de estos bosques son, una por una, las de la lista (y no sobra ninguna).
bool TreeSlots::covers(std::span<const Forest> forests) const {
    std::array<bool, kSlots> used{};
    for (const Forest& forest : forests) {
        for (std::size_t i = 0; i < kPerForest; ++i) {
            if (!forest.planted[i]) continue;
            const auto at = std::find(species_.begin(), species_.end(), forest.species[i]);
            if (at == species_.end()) return false;
            used[static_cast<std::size_t>(at - species_.begin())] = true;
        }
    }
    return std::all_of(used.begin(), used.begin() + static_cast<std::ptrdiff_t>(species_.size()), [](bool u) { return u; });
}

TreeSlots::Map TreeSlots::of(std::uint64_t forest) const {
    const auto found = maps_.find(forest);
    return found != maps_.end() ? found->second : Map{0, 1, 2};
}

bool TreeSlots::assign(std::span<const Forest> forests) {
    if (forests.empty()) return false;
    const std::vector<asset::TreeSpecies> species_before = species_;
    const std::unordered_map<std::uint64_t, Map> maps_before = std::move(maps_);
    maps_ = {};
    // El aspecto (realista o clasico) es uno para todos: si cambia, se empieza de cero.
    const bool other_look = !species_.empty() && species_.front().look != forests.front().species.front().look;
    if (other_look || (restarted_ && !covers(forests))) {
        species_.clear();
        seeds_.clear();
        used_at_.clear();
    }
    restarted_ = false;
    ++serial_;
    std::array<int, kSlots> users{};
    std::vector<Map> found(forests.size(), Map{kNone, kNone, kNone});
    const auto take = [&](std::size_t f, std::size_t i, std::size_t slot) {
        found[f][i] = static_cast<std::uint8_t>(slot);
        used_at_[slot] = serial_;
        ++users[slot];
    };
    const auto mine = [&](std::size_t f, std::size_t slot) {  // ya es de otra especie de ese bosque
        return std::find(found[f].begin(), found[f].end(), static_cast<std::uint8_t>(slot)) != found[f].end();
    };
    // El hueco con esa especie: con sus mismos arboles o, si no, con los del que la lleva
    // en otro sitio. (Dos especies iguales de un bosque no comparten: son arboles distintos.)
    const auto match = [&](std::size_t f, std::size_t i) {
        const Forest& forest = forests[f];
        for (const bool exact : {true, false}) {
            for (std::size_t s = 0; s < species_.size(); ++s) {
                if (mine(f, s)) continue;
                if (exact ? species_[s] == forest.species[i]
                          : sameTree(species_[s], seeds_[s], forest.species[i], forest.seed)) {
                    return s;
                }
            }
        }
        return kSlots;
    };
    // Primero todas las que ya estan: sus huecos no se tocan.
    for (std::size_t f = 0; f < forests.size(); ++f) {
        for (std::size_t i = 0; i < kPerForest; ++i) {
            if (!forests[f].planted[i]) continue;
            const std::size_t slot = match(f, i);
            if (slot < kSlots) take(f, i, slot);
        }
    }
    // Y luego las nuevas.
    for (std::size_t f = 0; f < forests.size(); ++f) {
        const Forest& forest = forests[f];
        const auto before = maps_before.find(forest.id);
        for (std::size_t i = 0; i < kPerForest; ++i) {
            if (!forest.planted[i] || found[f][i] != kNone) continue;
            std::size_t slot = match(f, i);  // (la puede haber traido un bosque de antes)
            if (slot < kSlots) {
                take(f, i, slot);
                continue;
            }
            const auto put = [&](std::size_t s) {
                species_[s] = forest.species[i];
                seeds_[s] = forest.seed;
                take(f, i, s);
            };
            // Cambio la especie de este bosque: en su hueco, si nadie mas lo usa.
            if (before != maps_before.end() && before->second[i] < species_.size() && users[before->second[i]] == 0) {
                put(before->second[i]);
                continue;
            }
            if (species_.size() < kSlots) {
                species_.push_back(forest.species[i]);
                seeds_.push_back(forest.seed);
                used_at_.push_back(serial_);
                take(f, i, species_.size() - 1);
                continue;
            }
            for (std::size_t s = 0; s < kSlots; ++s) {
                if (users[s] == 0 && (slot >= kSlots || used_at_[s] < used_at_[slot])) slot = s;
            }
            if (slot < kSlots) {
                put(slot);
                continue;
            }
            for (std::size_t s = 0; s < kSlots && slot >= kSlots; ++s) {
                if (species_[s].kind == forest.species[i].kind) slot = s;
            }
            if (slot >= kSlots) slot = found[0][i] != kNone ? found[0][i] : i;
            take(f, i, slot);
        }
    }
    for (std::size_t f = 0; f < forests.size(); ++f) {
        // Las que no se plantan no tienen arboles: el sitio de cualquiera de las otras.
        std::uint8_t any = 0;
        for (const std::uint8_t s : found[f]) {
            if (s != kNone) any = s;
        }
        for (std::uint8_t& s : found[f]) {
            if (s == kNone) s = any;
        }
        maps_[forests[f].id] = found[f];
    }
    return species_ != species_before || maps_ != maps_before;
}

void remapSpecies(std::span<gfx::FoliageInstance> instances, const TreeSlots::Map& slots) {
    if (slots == TreeSlots::Map{0, 1, 2}) return;
    for (gfx::FoliageInstance& instance : instances) {
        const std::uint32_t local = instance.species();
        if (local < slots.size()) instance.setSpecies(slots[local]);
    }
}

}  // namespace cramion::foliage
