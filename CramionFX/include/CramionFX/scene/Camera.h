#ifndef CRAMION_SCENE_CAMERA_H
#define CRAMION_SCENE_CAMERA_H

#include "CramionFX/core/Math.h"

#include <cstdint>

namespace cramion::dm {
class Input;
}

namespace cramion::scene {

// Arma en primera persona (viewmodel, RM-capas): los actores de `layers` se
// dibujan con su propio campo de vision y comprimidos al principio del rango
// de profundidad (`depth_range`, fraccion de [0, 1]): no atraviesan paredes y
// se iluminan, reciben sombra y llevan vectores de movimiento como los demas.
// `near_plane`: lo mas cerca que puede quedar el arma (se aleja lo necesario
// para no cortarse con el plano cercano de la camara). layers = 0: apagado.
struct CameraViewmodel {
    std::uint32_t layers = 0;
    float fov_y = core::radians(60.0f);
    float near_plane = 0.01f;
    float depth_range = 0.02f;
    // RM2-capas: el arma proyecta su sombra (desde su sitio real, no desde el
    // del campo de vision del viewmodel) en el sol y en las luces locales.
    bool casts_shadows = false;
    // RM2-capas: tambien en VR, sin tocar el campo de vision (el del casco) ni
    // la escala: solo la profundidad comprimida (no atraviesa paredes y la
    // vista estereo sigue bien porque la geometria no se mueve).
    bool in_vr = false;
    bool active() const { return layers != 0; }
};

// Camara libre en primera persona.
//
// Controles:
//   W A S D            avanzar / desplazarse
//   Espacio / Control  subir / bajar
//   Shift              moverse mas rapido
//   Raton derecho      mirar alrededor (arrastrando)
//   Rueda              cambiar la velocidad de movimiento
class Camera {
public:
    void setPosition(const core::Vec3& position) { position_ = position; }
    void setRotation(float yaw_radians, float pitch_radians);

    // Mira hacia un punto desde la posicion actual.
    void lookAt(const core::Vec3& target);

    // Aplica la entrada de este frame. `delta_seconds` viene del reloj.
    void update(const dm::Input& input, float delta_seconds);

    // Relacion de aspecto de la ventana; se aplica a la proyeccion.
    void setAspectRatio(float aspect) { aspect_ = (aspect > 0.0f) ? aspect : 1.0f; }
    void setFovY(float radians) {
        fov_y_ = radians;
        asymmetric_ = false;
    }
    // Campo de vision asimetrico (cada ojo de un casco de VR): angulos en
    // radianes hacia la izquierda (negativo), derecha, arriba y abajo
    // (negativo). fovY/aspectRatio quedan como el cono que lo abarca (sombras).
    void setFovAngles(float left, float right, float up, float down);
    void setClipPlanes(float near_plane, float far_plane) {
        near_plane_ = near_plane > 0.0f ? near_plane : 0.01f;
        far_plane_ = far_plane > near_plane_ ? far_plane : near_plane_ + 1.0f;
    }

    // Orientacion libre, sin el limite de cabeceo del raton: mira hacia
    // `forward` con `up` arriba. La usan las caras de la sonda de reflexion
    // (arriba y abajo miran en vertical).
    void setOrientation(const core::Vec3& forward, const core::Vec3& up);

    // Proyeccion ortografica (juegos 2D, vistas de planta): sin perspectiva;
    // `half_height` es la mitad de lo que se ve en vertical, en metros (el
    // "Size" de la camara de Unity). El ancho sale de la relacion de aspecto.
    void setOrthographic(bool enabled, float half_height = 5.0f) {
        orthographic_ = enabled;
        ortho_size_ = half_height > 0.001f ? half_height : 0.001f;
    }
    bool orthographic() const { return orthographic_; }
    float orthoSize() const { return ortho_size_; }

    // --- Capas de render (RM-capas) ---
    // Culling mask (bit i = capa i, como el de Unity): lo que esta camara
    // dibuja. Un actor se ve si (Actor::layers & mascara) != 0; si no, solo
    // queda su sombra. Por defecto todas: sin cambios.
    void setCullingMask(std::uint32_t mask) { culling_mask_ = mask; }
    std::uint32_t cullingMask() const { return culling_mask_; }

    // Arma en primera persona (viewmodel): ver CameraViewmodel, arriba.
    using Viewmodel = CameraViewmodel;
    void setViewmodel(const Viewmodel& viewmodel) { viewmodel_ = viewmodel; }
    const Viewmodel& viewmodel() const { return viewmodel_; }

    // Capas que ve la sonda de reflexion que sigue a esta camara (RM2-capas).
    // Sin mascara propia (por defecto) la sonda ve lo mismo que la camara.
    void setReflectionMask(std::uint32_t mask, bool custom) {
        reflection_mask_ = mask;
        reflection_custom_ = custom;
    }
    std::uint32_t reflectionMask() const { return reflection_custom_ ? reflection_mask_ : culling_mask_; }
    bool reflectionMaskCustom() const { return reflection_custom_; }

    core::Mat4 view() const;
    core::Mat4 projection() const;

    const core::Vec3& position() const { return position_; }
    core::Vec3 forward() const;
    core::Vec3 right() const;
    core::Vec3 up() const;

    float fovY() const { return fov_y_; }
    float aspectRatio() const { return aspect_; }
    float nearPlane() const { return near_plane_; }
    float farPlane() const { return far_plane_; }
    float moveSpeed() const { return move_speed_; }
    // Velocidad al volar (m/s); la rueda del raton la cambia igual.
    void setMoveSpeed(float speed) { move_speed_ = speed < 1.0f ? 1.0f : (speed > 200.0f ? 200.0f : speed); }

private:
    core::Vec3 position_{0.0f, 40.0f, 0.0f};

    float yaw_ = -core::kPi * 0.5f;  // Mirando hacia -Z.
    float pitch_ = -0.25f;

    // setOrientation(): sustituye a yaw y pitch.
    bool free_orientation_ = false;
    core::Vec3 free_forward_{0.0f, 0.0f, -1.0f};
    core::Vec3 free_up_{0.0f, 1.0f, 0.0f};

    float fov_y_ = core::radians(70.0f);
    bool asymmetric_ = false;
    float tan_left_ = -1.0f, tan_right_ = 1.0f, tan_up_ = 1.0f, tan_down_ = -1.0f;
    float aspect_ = 16.0f / 9.0f;
    bool orthographic_ = false;
    float ortho_size_ = 5.0f;
    float near_plane_ = 0.1f;
    float far_plane_ = 500.0f;

    std::uint32_t culling_mask_ = 0xFFFFFFFFu;
    Viewmodel viewmodel_{};
    std::uint32_t reflection_mask_ = 0xFFFFFFFFu;
    bool reflection_custom_ = false;

    float move_speed_ = 14.0f;
    float mouse_sensitivity_ = 0.0028f;
};

}  // namespace cramion::scene

#endif  // CRAMION_SCENE_CAMERA_H
