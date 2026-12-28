#ifndef CRAMION_CORE_VFX_WEAPON_TRAIL_H
#define CRAMION_CORE_VFX_WEAPON_TRAIL_H

// Estela de arma: el aire que corta una espada, un hacha o una lanza. Va en el objeto del arma, con los dos extremos de la
// hoja en su espacio. Cada frame apunta por donde ha pasado la hoja y entre dos frames sigue el arco (Catmull-Rom), asi que
// un golpe rapido a 30 FPS sale curvo y no a trozos. Se enciende sola cuando la hoja gira deprisa: correr o caer con el arma
// en la mano no deja estela.

#include "CramionCore/ecs/Reflection.h"

#include <CramionFX/core/Math.h>

#include <vector>

namespace cramion::ecs {
class World;
}

namespace cramion::gfx {
class VulkanRenderer;
struct WeaponTrailVertex;
}

namespace cramion::vfx {

struct WeaponTrail {
    // Una posicion de la hoja, en el mundo.
    struct Sample {
        core::Vec3 base{};
        core::Vec3 tip{};
        float age = 0.0f;       // s
        float strength = 0.0f;  // 0 = parada, 1 = corta el aire
        float along = 0.0f;     // m que lleva recorridos la punta
    };

    bool enabled = true;
    int style = 0;  // 0 acero, 1 energia, 2 fuego, 3 hielo
    core::Vec3 base{0.0f, 0.15f, 0.0f};
    core::Vec3 tip{0.0f, 1.0f, 0.0f};
    core::Vec3 color{1.0f, 1.0f, 1.0f};  // sRGB; multiplica al del estilo
    float intensity = 1.0f;
    float opacity = 1.0f;
    float lifetime = 0.2f;    // s
    float min_speed = 4.0f;   // m/s de la punta respecto a la empunadura a los que empieza a verse
    float distortion = 1.0f;  // cuanto tuerce el aire lo de detras

    std::vector<Sample> samples;  // de la mas vieja a la mas nueva (no se guarda)
    float travelled = 0.0f;
    bool has_last = false;
    core::Vec3 last_base{};
    core::Vec3 last_tip{};

    void reflect(ecs::PropertyVisitor& v);
};

// Apunta donde esta la hoja tras `dt` segundos (0 = en pausa: no cambia nada).
void advanceWeaponTrail(WeaponTrail& trail, const core::Mat4& world, float dt);
// Anade los triangulos de la estela a `out`.
void buildWeaponTrail(const WeaponTrail& trail, float seed, std::vector<gfx::WeaponTrailVertex>& out);

void registerWeaponTrailComponents();
// Avanza las estelas y las manda al render.
void syncWeaponTrails(ecs::World& world, gfx::VulkanRenderer& renderer, float delta_seconds);

}  // namespace cramion::vfx

#endif  // CRAMION_CORE_VFX_WEAPON_TRAIL_H
