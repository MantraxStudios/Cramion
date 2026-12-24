#include "CramionFX/scene/ShadowCascades.h"

#include <algorithm>
#include <cmath>

namespace cramion::scene {

using core::Mat4;
using core::Vec3;
using core::Vec4;

namespace {

// Las 8 esquinas del cubo de recorte en coordenadas normalizadas de Vulkan:
// x,y en [-1, 1] y z en [0, 1].
constexpr std::array<Vec3, 8> kClipCorners = {{
    {-1.0f, -1.0f, 0.0f}, {1.0f, -1.0f, 0.0f}, {1.0f, 1.0f, 0.0f}, {-1.0f, 1.0f, 0.0f},
    {-1.0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 1.0f},
}};

}  // namespace

void ShadowCascades::setShadowDistance(float distance) {
    shadow_distance_ = std::max(distance, 10.0f);
}

void ShadowCascades::setDistribution(float distribution) {
    distribution_ = std::clamp(distribution, 0.0f, 1.0f);
}

void ShadowCascades::update(const Camera& camera, const DirectionalLight& sun,
                            std::uint32_t shadow_map_size) {
    const float near_plane = camera.nearPlane();
    const float far_plane = std::min(camera.farPlane(), shadow_distance_);
    // El reparto logaritmico se calcula desde un near efectivo, no desde el de
    // la camara: con near = 0.1 las primeras cascadas serian de centimetros y
    // la ultima tendria que tragarse toda la escena.
    const float distribution_near = std::max(near_plane, far_plane * kDistributionNearFraction);
    const float range = far_plane - distribution_near;
    const float ratio = far_plane / distribution_near;

    const Vec3 light_direction = core::normalize(sun.direction);
    const Mat4 camera_view = camera.view();
    const auto map_size = static_cast<float>(shadow_map_size);

    float split_near = near_plane;
    float previous_split = near_plane;

    for (std::uint32_t i = 0; i < kShadowCascadeCount; ++i) {
        // --- 1) Donde acaba esta cascada ---
        // Mezcla del reparto logaritmico (mas texeles cerca, que es donde se
        // nota) con el uniforme (evita que la primera cascada sea diminuta).
        const float fraction = static_cast<float>(i + 1) / static_cast<float>(kShadowCascadeCount);
        const float logarithmic = distribution_near * std::pow(ratio, fraction);
        const float uniform = distribution_near + range * fraction;
        float split_far = distribution_ * logarithmic + (1.0f - distribution_) * uniform;
        if (i + 1 < kShadowCascadeCount) {
            // A mano (Light > Cascadas): el corte pedido, siempre detras del
            // anterior y con sitio para las que quedan.
            if (manual_splits_[i] > 0.0f) split_far = manual_splits_[i];
            const float left = static_cast<float>(kShadowCascadeCount - 1 - i);
            split_far = std::max(split_far, previous_split * 1.05f + 0.25f);
            split_far = std::min(split_far, far_plane * (1.0f - 0.04f * left));
        }
        previous_split = split_far;

        // --- 2) Las 8 esquinas de esta seccion del frustum, en el mundo ---
        // Camara ortografica: la seccion es una caja (la misma que su
        // proyeccion), no un tronco de piramide.
        const float ortho_half_width = camera.orthoSize() * camera.aspectRatio();
        const Mat4 section_projection =
            camera.orthographic()
                ? core::orthographic(-ortho_half_width, ortho_half_width, -camera.orthoSize(),
                                     camera.orthoSize(), split_near, split_far)
                : core::perspective(camera.fovY(), camera.aspectRatio(), split_near, split_far);
        const Mat4 inverse_view_projection = core::inverse(section_projection * camera_view);

        std::array<Vec3, 8> corners{};
        for (std::size_t corner = 0; corner < kClipCorners.size(); ++corner) {
            const Vec4 world = inverse_view_projection *
                               Vec4{kClipCorners[corner].x, kClipCorners[corner].y,
                                    kClipCorners[corner].z, 1.0f};
            corners[corner] = Vec3{world.x, world.y, world.z} * (1.0f / world.w);
        }

        // --- 3) Esfera que envuelve la seccion ---
        // Usar una esfera en vez de una caja hace que el area cubierta no
        // dependa de hacia donde mire la camara: sin esto, las sombras hierven
        // al girar.
        Vec3 center{};
        for (const Vec3& corner : corners) {
            center += corner;
        }
        center *= 1.0f / static_cast<float>(corners.size());

        float radius = 0.0f;
        for (const Vec3& corner : corners) {
            radius = std::max(radius, core::length(corner - center));
        }
        // Se redondea hacia arriba para que pequenas variaciones numericas no
        // cambien la escala de la proyeccion cada frame.
        radius = std::ceil(radius * 16.0f) / 16.0f;

        // --- 4) Camara de la luz mirando al centro de la esfera ---
        // El "arriba" se elige para que nunca sea paralelo a la luz.
        const Vec3 up = (std::abs(light_direction.y) > 0.99f) ? Vec3{0.0f, 0.0f, 1.0f}
                                                              : Vec3{0.0f, 1.0f, 0.0f};

        const float depth_range = 2.0f * radius + caster_margin_;
        const Vec3 light_eye = center - light_direction * (radius + caster_margin_);

        const Mat4 light_view = core::lookAt(light_eye, center, up);
        Mat4 light_projection =
            core::orthographic(-radius, radius, -radius, radius, 0.0f, depth_range);

        Mat4 light_view_projection = light_projection * light_view;

        // --- 5) Ajuste a la rejilla de texeles ---
        // Sin esto, al desplazarse la camara la proyeccion se mueve fracciones
        // de texel y los bordes de sombra parpadean.
        const Vec4 origin = light_view_projection * Vec4{0.0f, 0.0f, 0.0f, 1.0f};
        const float texels_x = origin.x * map_size * 0.5f;
        const float texels_y = origin.y * map_size * 0.5f;

        const float offset_x = (std::round(texels_x) - texels_x) * 2.0f / map_size;
        const float offset_y = (std::round(texels_y) - texels_y) * 2.0f / map_size;

        light_view_projection.m[3][0] += offset_x;
        light_view_projection.m[3][1] += offset_y;

        cascades_[i].light_view_projection = light_view_projection;
        cascades_[i].split_distance = split_far;
        cascades_[i].texel_world_size = (2.0f * radius) / map_size;

        // La siguiente cascada arranca algo antes de donde acaba esta, para que
        // haya solape donde mezclar las dos y la transicion no se vea.
        split_near = split_far * 0.96f;
    }
}

std::uint32_t farShadowRadii(float near_distance, float far_distance, std::array<float, kFarShadowLevels>& radii) {
    const float start = std::max(near_distance, 10.0f);
    const float span = std::max(far_distance / start, 1.5f);
    // Hasta unas 4,5 veces entre un nivel y el siguiente: menos niveles si no
    // hace falta llegar lejos.
    std::uint32_t count = 1;
    while (count < kFarShadowLevels && std::pow(span, 1.0f / static_cast<float>(count)) > 4.5f) ++count;
    const float ratio = std::pow(span, 1.0f / static_cast<float>(count));
    float radius = start;
    for (std::uint32_t i = 0; i < kFarShadowLevels; ++i) {
        if (i < count) radius *= ratio;
        radii[i] = radius;
    }
    return count;
}

SunShadowVolume shadowVolume(const ShadowCascade& cascade, const Vec3& light_direction, std::uint32_t shadow_map_size,
                             float caster_margin) {
    // El centro de la esfera de la cascada: la caja va de `caster_margin`
    // metros por detras de ella (hacia el sol) a su borde lejano.
    const float sphere = cascade.texel_world_size * static_cast<float>(std::max(shadow_map_size, 1u)) * 0.5f;
    const float depth_range = std::max(2.0f * sphere + caster_margin, 1e-3f);
    const Vec4 c = core::inverse(cascade.light_view_projection) *
                   Vec4{0.0f, 0.0f, (sphere + caster_margin) / depth_range, 1.0f};
    const float w = std::abs(c.w) > 1e-6f ? c.w : 1.0f;
    return SunShadowVolume{Vec3{c.x, c.y, c.z} * (1.0f / w), sphere, core::normalize(light_direction) * -1.0f};
}

FarShadowLevel fitFarShadow(const Vec3& center, const Vec3& light_direction, float radius, std::uint32_t tile_size) {
    FarShadowLevel level;
    const Vec3 direction =
        core::length(light_direction) > 1e-6f ? core::normalize(light_direction) : Vec3{0.0f, -1.0f, 0.0f};
    const Vec3 up = (std::abs(direction.y) > 0.99f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{0.0f, 1.0f, 0.0f};
    const auto size = static_cast<float>(std::max(tile_size, 1u));
    // La camara del sol mira al centro desde el borde de la esfera (con un 5 %
    // de aire delante y detras).
    const float half_depth = radius * 1.05f;
    const Mat4 view = core::lookAt(center - direction * half_depth, center, up);
    Mat4 matrix = core::orthographic(-radius, radius, -radius, radius, 0.0f, 2.0f * half_depth) * view;
    // A la rejilla de texeles: al redibujarlo desde otro sitio los bordes caen
    // en los mismos texeles y no saltan.
    const Vec4 origin = matrix * Vec4{0.0f, 0.0f, 0.0f, 1.0f};
    const float x = origin.x * size * 0.5f;
    const float y = origin.y * size * 0.5f;
    matrix.m[3][0] += (std::round(x) - x) * 2.0f / size;
    matrix.m[3][1] += (std::round(y) - y) * 2.0f / size;
    level.light_view_projection = matrix;
    level.center = center;
    level.radius = radius;
    level.texel_world_size = 2.0f * radius / size;
    return level;
}

void ShadowCascades::fitStatic(const core::Aabb& world_box, const DirectionalLight& sun, std::uint32_t shadow_map_size) {
    const Vec3 light_direction = core::length(sun.direction) > 1e-6f ? core::normalize(sun.direction) : Vec3{0.0f, -1.0f, 0.0f};
    const Vec3 up = (std::abs(light_direction.y) > 0.99f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{0.0f, 1.0f, 0.0f};
    const Vec3 center = (world_box.min + world_box.max) * 0.5f;
    const float radius = std::max(core::length(world_box.max - world_box.min) * 0.5f, 0.5f);
    // La camara del sol mirando al centro de la caja desde fuera de ella.
    const Vec3 eye = center - light_direction * (radius + caster_margin_);
    const Mat4 view = core::lookAt(eye, center, up);
    // La caja (sus 8 esquinas) vista desde el sol: el encuadre justo.
    float lo_x = 1e30f, hi_x = -1e30f, lo_y = 1e30f, hi_y = -1e30f, lo_z = 1e30f, hi_z = -1e30f;
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) ? world_box.max.x : world_box.min.x, (i & 2) ? world_box.max.y : world_box.min.y,
                          (i & 4) ? world_box.max.z : world_box.min.z};
        const Vec4 p = view * Vec4{corner.x, corner.y, corner.z, 1.0f};
        lo_x = std::min(lo_x, p.x);
        hi_x = std::max(hi_x, p.x);
        lo_y = std::min(lo_y, p.y);
        hi_y = std::max(hi_y, p.y);
        lo_z = std::min(lo_z, p.z);
        hi_z = std::max(hi_z, p.z);
    }
    // Cuadrado (mismo texel en x e y) y ajustado a la rejilla de texeles.
    const auto map_size = static_cast<float>(std::max(shadow_map_size, 1u));
    // Un texel de margen: al ajustar el centro a la rejilla (medio texel como
    // mucho) la caja sigue dentro.
    float side = std::max(hi_x - lo_x, hi_y - lo_y);
    const float texel = std::max(side / std::max(map_size - 1.0f, 1.0f), 1e-4f);
    side = texel * map_size;
    const float cx = std::round((lo_x + hi_x) * 0.5f / texel) * texel;
    const float cy = std::round((lo_y + hi_y) * 0.5f / texel) * texel;
    // La vista de Vulkan mira hacia -z: la profundidad va de -hi_z a -lo_z.
    const float near_plane = std::max(-hi_z - 1.0f, 0.0f);
    const float far_plane = -lo_z + 1.0f;
    const Mat4 projection =
        core::orthographic(cx - side * 0.5f, cx + side * 0.5f, cy - side * 0.5f, cy + side * 0.5f, near_plane, far_plane);
    const Mat4 view_projection = projection * view;
    for (ShadowCascade& cascade : cascades_) {
        cascade.light_view_projection = view_projection;
        cascade.split_distance = 1e9f;
        cascade.texel_world_size = texel;
    }
}

}  // namespace cramion::scene
