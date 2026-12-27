#ifndef CRAMION_CORE_TREE_SLOTS_H
#define CRAMION_CORE_TREE_SLOTS_H

// Que especies de arboles hay en la escena y en que hueco de la tarjeta grafica va
// cada una. Cada bosque (Foliage) trae hasta tres, numeradas 0, 1 y 2 en su siembra;
// gfx::FoliagePass dibuja hasta kSpecies a la vez para toda la escena. Antes solo se
// dibujaban las tres del bosque que manda: los demas salian con sus arboles.
//
//   - Dos bosques con la misma especie (tipo, altura, hojas, ramas, semilla) comparten
//     hueco, aunque en uno sea la primera y en el otro la tercera.
//   - El que manda va el primero: con un solo bosque, sus especies son los huecos 0, 1 y
//     2, como siempre.
//   - Un hueco no se mueve mientras alguien lo use, ni se vacia al irse su bosque: con
//     streaming, la celda que vuelve encuentra sus arboles hechos.
//   - Al cambiar una especie en el Inspector se rehace su hueco (si es solo suyo).
//   - Cuando no caben mas: el hueco que lleva mas tiempo sin usarse; si todos se usan,
//     el de otro arbol del mismo tipo; y si no lo hay, el del bosque que manda.

#include <CramionFX/asset/TreeGenerator.h>
#include <CramionFX/vk/FoliagePass.h>

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace cramion::foliage {

class TreeSlots {
public:
    static constexpr std::size_t kSlots = gfx::FoliagePass::kSpecies;
    static constexpr std::size_t kPerForest = 3;
    // El hueco de cada especie de un bosque.
    using Map = std::array<std::uint8_t, kPerForest>;

    struct Forest {
        std::uint64_t id = 0;  // la entidad
        std::array<asset::TreeSpecies, kPerForest> species{};
        std::array<bool, kPerForest> planted{true, true, true};  // las que no, no ocupan hueco
        std::uint32_t seed = 0;  // Foliage::tree_seed (la de cada especie lleva ademas su numero)
    };

    // Reparte los huecos entre los bosques de ahora (el primero, el que manda). true si
    // cambio la lista de especies o el sitio de alguna.
    bool assign(std::span<const Forest> forests);
    // Lo que se dibuja: el hueco `i` es el arbol `i` (FoliagePass::setSpecies).
    const std::vector<asset::TreeSpecies>& species() const { return species_; }
    // Los huecos de un bosque del ultimo reparto (si no estaba, 0, 1 y 2).
    Map of(std::uint64_t forest) const;
    // Otra escena: el proximo reparto empieza de cero, salvo que sus especies sean justo
    // las que hay (Play y Stop, o volver a cargarla: no se rehace ni un arbol).
    void restart();
    void clear();

private:
    bool covers(std::span<const Forest> forests) const;

    bool restarted_ = false;
    std::vector<asset::TreeSpecies> species_;
    std::vector<std::uint32_t> seeds_;     // por hueco: Forest::seed
    std::vector<std::uint64_t> used_at_;   // y el ultimo reparto que lo uso
    std::unordered_map<std::uint64_t, Map> maps_;
    std::uint64_t serial_ = 0;
};

// Cambia la especie de unos arboles recien sembrados (0, 1 y 2) por su hueco.
void remapSpecies(std::span<gfx::FoliageInstance> instances, const TreeSlots::Map& slots);

}  // namespace cramion::foliage

#endif  // CRAMION_CORE_TREE_SLOTS_H
