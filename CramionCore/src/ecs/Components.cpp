#include "CramionCore/ecs/Components.h"
#include "CramionCore/anim/Keyframes.h"

#include "CramionCore/ecs/MathUtil.h"
#include "CramionCore/ecs/Outline.h"
#include "CramionCore/ecs/RenderPipelineSettings.h"
#include "CramionCore/ecs/World.h"
#include "CramionCore/environment/Environment.h"
#include "SerializerInternal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace cramion::ecs {

std::string plainName(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == 0xC3 && i + 1 < text.size()) {  // UTF-8: de U+00C0 a U+00FF
            const auto d = static_cast<unsigned char>(static_cast<unsigned char>(text[++i]) | 0x20u);
            if (d >= 0xA0 && d <= 0xA5) out += 'a';
            else if (d >= 0xA8 && d <= 0xAB) out += 'e';
            else if (d >= 0xAC && d <= 0xAF) out += 'i';
            else if (d == 0xB1) out += 'n';
            else if (d >= 0xB2 && d <= 0xB6) out += 'o';
            else if (d >= 0xB9 && d <= 0xBC) out += 'u';
            continue;
        }
        if (c == '_' || c == '-' || c == ' ') {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else {
            out += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// -----------------------------------------------------------------------------
// Transform
// -----------------------------------------------------------------------------

void Transform::reflect(PropertyVisitor& v) {
    v.field({"position", "Posicion"}, position, Vec3Kind::Position);
    v.field({"rotation", "Rotacion", "Grados, orden YXZ (como Unity)"}, euler, Vec3Kind::Euler);
    v.field({"scale", "Escala"}, scale, Vec3Kind::Scale);
}

// Se edito por reflexion (Inspector o carga): los grados mandan.
void Transform::onChanged(World& world, entt::entity entity) {
    Transform& t = world.registry().get<Transform>(entity);
    t.rotation = quatFromEulerDegrees(t.euler);
    world.markTransformDirty(entity);
}

// -----------------------------------------------------------------------------
// Renderizado
// -----------------------------------------------------------------------------

void MeshRenderer::reflect(PropertyVisitor& v) {
    v.asset({"model", "Modelo"}, model, assets::AssetType::Model);
    v.field({"part", "Pieza", "Indice de la pieza del modelo (cada malla importada)"}, part, 0, 4096);
    v.field({"visible", "Visible"}, visible);
    static constexpr std::array<const char*, 3> kShadows = {"No", "Si", "Solo sombras"};
    enumField(v, {"cast_shadows", "Proyecta sombras",
                  "Solo sombras: la camara no lo ve, pero su sombra si"},
              cast_shadows, kShadows);
    v.field({"lightmap_scale", "Escala en lightmap",
             "Resolución de su lightmap respecto a la de la escena. 0 = sin lightmap (lo iluminan las sondas)"},
            lightmap_scale, FloatRange{0.0f, 8.0f, 0.05f, "%.2f"});
    // Por instancia: no rompen el lote ni piden otro material.
    v.field({"tint", "Tinte", "Multiplica al color de sus materiales solo en este objeto (color de equipo, golpe)"},
            tint, Vec3Kind::Color);
    v.field({"alpha", "Opacidad", "Solo en este objeto. Opaco: se disuelve con un tramado; transparente: mezcla"},
            alpha, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"emission_scale", "Escala de emision", "Multiplica a la emision de sus materiales (0 = apagada)"},
            emission_scale, FloatRange{0.0f, 64.0f, 0.05f, "%.2f"});
    v.field({"receive_decals", "Recibe decals", "Si los decals (estampas, charcos, indicadores) lo pintan"},
            receive_decals);
    v.field({"smooth_fade", "Fundido suave",
             "Con opacidad < 1: se mezcla como un transparente (suave) en vez de disolverse con tramado "
             "(ajedrezado). Cuesta mas mientras se funde"},
            smooth_fade);
    v.layerMask({"render_layers", "Capas de render",
                 "Las camaras lo dibujan si su Culling Mask incluye alguna de sus capas; las luces, su sombra "
                 "si sus Capas con sombra incluyen alguna (nombres: capas del proyecto)"},
                render_layers);
    // INSTANCE_DATA(i) de su .crshader: xyz y w por separado (el visitante no
    // tiene Vec4). Cero = sin datos.
    static constexpr Meta kDataXyz[kInstanceDataCount] = {
        {"instance_data0", "Datos de instancia 0", "INSTANCE_DATA(0).xyz en su .crshader"},
        {"instance_data1", "Datos de instancia 1", "INSTANCE_DATA(1).xyz en su .crshader"}};
    static constexpr Meta kDataW[kInstanceDataCount] = {
        {"instance_data0_w", "Datos de instancia 0 (w)", "INSTANCE_DATA(0).w en su .crshader"},
        {"instance_data1_w", "Datos de instancia 1 (w)", "INSTANCE_DATA(1).w en su .crshader"}};
    for (int k = 0; k < kInstanceDataCount; ++k) {
        core::Vec4& d = instance_data[k];
        core::Vec3 xyz{d.x, d.y, d.z};
        float w = d.w;
        const bool changed_xyz = v.field(kDataXyz[k], xyz, Vec3Kind::Position);
        const bool changed_w = v.field(kDataW[k], w, FloatRange{0.0f, 0.0f, 0.01f, "%.3f"});
        if (changed_xyz || changed_w) d = core::Vec4{xyz.x, xyz.y, xyz.z, w};
    }
    v.field({"vertex_color", "Color de vertice",
             "Multiplica el color de sus materiales por el color de vertice del modelo (COLOR_0), solo en este "
             "objeto. Si el modelo no lo trae, no cambia nada"},
            vertex_color);
    // El Inspector los dibuja aparte (con el nombre de cada hueco).
    if (v.wantsAllFields()) {
        listField(v, {"materials", "Materiales"}, materials, [](assets::AssetRef& ref, PropertyVisitor& item) {
            item.asset({"material", "Material"}, ref, assets::AssetType::Material);
        });
        // Pesos de las formas de mezcla (el Inspector tambien los dibuja aparte,
        // con los nombres del modelo). Vacia no se escribe: las escenas de
        // antes y las que no los usan quedan igual.
        if (!blend_shapes.empty() || !v.writer()) {
            listField(v, {"blend_shapes", "Formas de mezcla"}, blend_shapes,
                      [](BlendShapeWeight& item, PropertyVisitor& iv) {
                          iv.field({"name", "Forma"}, item.name);
                          iv.field({"weight", "Peso"}, item.weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
                      });
        }
    }
}

void Animator::reflect(PropertyVisitor& v) {
    v.asset({"controller", "Controlador", "Animator Controller (.cranimator): su maquina de estados elige el clip"},
            controller, assets::AssetType::AnimatorController);
    v.field({"clip", "Animacion", "Indice del clip (-1 = pose de reposo)"}, clip, -1, 1024);
    v.field({"clip_name", "Nombre del clip", "Si no esta vacio, elige el clip por nombre"},
            clip_name);
    v.field({"speed", "Velocidad"}, speed, FloatRange{-4.0f, 4.0f, 0.01f, "%.2f"});
    v.field({"loop", "Bucle"}, loop);
    v.field({"playing", "Reproduciendo"}, playing);
    v.field({"time", "Tiempo"}, time, FloatRange{0.0f, 0.0f, 0.01f, "%.2f s"});
    v.field({"blend_time", "Suavizado", "Sin controlador: segundos en que el cuerpo pasa de un clip al otro "
                                        "conservando su impulso (inercializacion; 0 = corte seco)"},
            blend_time, FloatRange{0.0f, 1.0f, 0.01f, "%.2f s"});
    static constexpr std::array<const char*, 5> kRootMotion = {"Apagado", "Transform", "Character Controller",
                                                               "Rigidbody", "Script (OnAnimatorMove)"};
    enumField(v, {"root_motion", "Root motion",
                  "En Play, lo que la raiz avanza y gira en la animacion mueve al personaje (ataques con avance, "
                  "esquivas). Script: llega OnAnimatorMove y lo aplica el script"},
              root_motion, kRootMotion);
    if (v.wantsAllFields() || root_motion != RootMotionMode::Off) {
        v.field({"root_bone", "Hueso raiz", "Vacio = el hueso mas alto del esqueleto (Hips)"}, root_bone);
    }
}

void Light::reflect(PropertyVisitor& v) {
    static constexpr std::array<const char*, 3> kTypes = {"Direccional", "Puntual", "Foco"};
    enumField(v, {"type", "Tipo"}, type, kTypes);
    v.field({"color", "Color"}, color, Vec3Kind::Color);
    v.field({"intensity", "Intensidad",
             "Direccional: multiplica al sol fisico. Puntual/foco: intensidad de la luz"},
            intensity, FloatRange{0.0f, 2000.0f, 0.1f, "%.2f"});
    const bool all = v.wantsAllFields();
    if (all || type != LightType::Directional) {
        v.field({"range", "Alcance", "Metros hasta los que llega la luz"}, range,
                FloatRange{0.1f, 500.0f, 0.1f, "%.1f m"});
    }
    if (all || type == LightType::Spot) {
        v.field({"inner_angle", "Angulo interior"}, inner_angle,
                FloatRange{1.0f, 89.0f, 0.5f, "%.1f°", true});
        v.field({"outer_angle", "Angulo exterior"}, outer_angle,
                FloatRange{1.0f, 89.0f, 0.5f, "%.1f°", true});
    }
    v.field({"cast_shadows", "Proyecta sombras"}, cast_shadows);
    if (all || cast_shadows) {
        v.field({"shadow_strength", "Fuerza de la sombra",
                 "Cuanto oscurece su sombra (Strength de Unity): 1 = completa, 0.5 = a medias, 0 = nada"},
                shadow_strength, FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
    }
    if (all || type != LightType::Directional) {
        v.field({"source_radius", "Radio de la fuente",
                 "Tamano de la bombilla. Con sombras por rayos: pequeno = sombra nitida, grande = borde suave "
                 "(una lampara, una ventana)"},
                source_radius, FloatRange{0.0f, 2.0f, 0.01f, "%.2f m"});
    }
    static constexpr std::array<const char*, 3> kBakeModes = {"Mixta", "Horneada", "Solo tiempo real"};
    enumField(v,
              {"bake_mode", "Modo (horneado)",
               "Mixta: luz y sombras en tiempo real, rebote horneado. Horneada: el sol se dibuja en tiempo real "
               "con sus sombras horneadas en el lightmap (sin coste de sombras); las puntuales y los focos, con "
               "su luz y sus sombras horneadas (no se dibujan). Solo tiempo real: el horneado la ignora"},
              bake_mode, kBakeModes);
    if (all || cast_shadows) {
        v.layerMask({"shadow_layers", "Capas con sombra",
                     "Capas de render (Mesh Renderer) cuya sombra proyecta esta luz"},
                    shadow_layers);
    }
    if (!all && (type != LightType::Directional || !cast_shadows)) return;
    if (v.beginGroup("Cascadas (CSM)")) {
        v.field({"csm_distance", "Distancia de sombras",
                 "Metros hasta los que llegan las cuatro cascadas nitidas. Mas lejos = sombras finas mas lejos, pero "
                 "menos detalle cerca (el mismo mapa cubre mas). 0 = automatico (100 m). Los equipos modestos usan "
                 "una parte; el jugador puede mandar otra con Graphics.set(\"shadow_distance\")"},
                csm_distance, FloatRange{0.0f, 1000.0f, 1.0f, "%.0f m"});
        v.field({"csm_distribution", "Reparto",
                 "Como se reparten las cascadas sin distancias a mano: 0 = tramos iguales, 1 = casi todo el detalle "
                 "junto a la camara"},
                csm_distribution, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"csm_split_1", "Cascada 1 hasta", "Metros donde acaba la mas nitida. 0 = automatico"}, csm_split_1,
                FloatRange{0.0f, 1000.0f, 0.5f, "%.1f m"});
        v.field({"csm_split_2", "Cascada 2 hasta", "Metros donde acaba la segunda. 0 = automatico"}, csm_split_2,
                FloatRange{0.0f, 1000.0f, 0.5f, "%.1f m"});
        v.field({"csm_split_3", "Cascada 3 hasta",
                 "Metros donde acaba la tercera (la cuarta llega a la distancia de sombras). 0 = automatico"},
                csm_split_3, FloatRange{0.0f, 1000.0f, 0.5f, "%.1f m"});
        v.field({"csm_blend", "Mezcla entre cascadas",
                 "Parte final de cada cascada que se funde con la siguiente, para que el cambio no se vea como una "
                 "linea. 0 = corte seco"},
                csm_blend, FloatRange{0.0f, 0.5f, 0.01f, "%.2f", true});
        v.field({"far_shadows", "Sombras lejanas",
                 "Mas alla de las cascadas: arboles, montes, casas y personajes grandes siguen dando sombra hasta el "
                 "horizonte (mapas aparte que se redibujan de vez en cuando). Sin ellas, lo lejano queda todo al sol"},
                far_shadows);
        if (all || far_shadows) {
            v.field({"far_shadow_distance", "Sombras lejanas hasta", "Metros. 0 = automatico: hasta donde haya algo cargado"},
                    far_shadow_distance, FloatRange{0.0f, 8000.0f, 10.0f, "%.0f m"});
        }
        v.endGroup();
    }
}

void Camera::reflect(PropertyVisitor& v) {
    v.field({"fov", "Campo de vision", "Vertical, en grados"}, fov,
            FloatRange{10.0f, 150.0f, 0.5f, "%.1f°", true});
    v.field({"near", "Plano cercano"}, near_plane, FloatRange{0.001f, 100.0f, 0.01f, "%.3f m"});
    v.field({"far", "Plano lejano"}, far_plane, FloatRange{1.0f, 100000.0f, 1.0f, "%.0f m"});
    v.field({"is_main", "Camara principal"}, is_main);
    v.field({"orthographic", "Ortográfica", "Sin perspectiva (juegos 2D)"}, orthographic);
    if (v.wantsAllFields() || orthographic) {
        v.field({"ortho_size", "Tamaño", "Mitad de lo que se ve en vertical (m)"}, ortho_size,
                FloatRange{0.05f, 10000.0f, 0.05f, "%.2f m"});
    }
    v.asset({"target_texture", "Target Texture",
             "Render Texture (.crrt) donde se dibuja lo que ve esta camara (pantallas, espejos, minimapas). "
             "Con una asignada no se usa como camara del juego"},
            target_texture, assets::AssetType::RenderTexture);
    v.layerMask({"culling_mask", "Culling Mask", "Capas de render que dibuja esta camara (Mesh Renderer, particulas, VFX, terrenos, bloques, vegetacion, agua, "
                 "sprites y decals)"},
                culling_mask);
    v.layerMask({"viewmodel_layers", "Capas del arma (viewmodel)",
                 "Arma en primera persona: estas capas se dibujan con su propio campo de vision y delante de todo "
                 "(no atraviesan paredes). Ninguna = apagado"},
                viewmodel_layers);
    if (v.wantsAllFields() || viewmodel_layers != 0u) {
        v.field({"viewmodel_fov", "Campo de vision del arma", "Vertical, en grados"}, viewmodel_fov,
                FloatRange{10.0f, 150.0f, 0.5f, "%.1f°", true});
        v.field({"viewmodel_near", "Plano cercano del arma", "Lo mas cerca del ojo que queda el arma"},
                viewmodel_near, FloatRange{0.001f, 1.0f, 0.001f, "%.3f m"});
        v.field({"viewmodel_depth", "Profundidad del arma",
                 "Parte del rango de profundidad que ocupa (delante de todo lo demas)"},
                viewmodel_depth, FloatRange{0.0005f, 0.5f, 0.001f, "%.4f"});
        v.field({"viewmodel_shadows", "El arma proyecta sombra",
                 "Su sombra (desde donde esta de verdad, no desde su campo de vision) en el sol y las luces locales"},
                viewmodel_shadows);
        v.field({"viewmodel_vr", "Arma tambien en VR",
                 "Con el casco: sin cambiar el campo de vision (el del casco), solo delante de todo"},
                viewmodel_vr);
    }
    v.field({"reflection_mask_custom", "Capas propias de la sonda",
             "La sonda de reflexion que sigue a esta camara ve sus propias capas (si no, las de la Culling Mask)"},
            reflection_mask_custom);
    if (v.wantsAllFields() || reflection_mask_custom) {
        v.layerMask({"reflection_mask", "Capas de la sonda", "Capas de render que ve la sonda de reflexion de esta camara"},
                    reflection_mask);
    }
}

void Sky::reflect(PropertyVisitor& v) {
    v.asset({"environment", "Cielo HDR"}, environment, assets::AssetType::Environment);
    v.field({"use_hdr", "Usar el HDR", "Si no, cielo fisico (dispersion atmosferica)"}, use_hdr);
    v.field({"clouds", "Nubes volumetricas"}, clouds);
    if (v.wantsAllFields() || clouds) {
        v.field({"cloud_coverage", "Cobertura", "0 = despejado, 1 = cubierto (por zonas: hay claros y masas)"},
                cloud_coverage, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"cloud_density", "Densidad", "Mas = nubes mas opacas y bases mas oscuras"}, cloud_density,
                FloatRange{0.05f, 3.0f, 0.01f, "%.2f", true});
        v.field({"cloud_type", "Tipo", "0 = estratos (capa baja y plana), 0.5 = cumulos, 1 = cumulonimbos (torres de tormenta)"},
                cloud_type, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"cloud_height", "Altura de la base (m)",
                 "A que altitud empiezan. Baja (200 a 1500) = mar de nubes con las montanas asomando; alta (3000 a 12000) "
                 "= nubes de altura. La camara puede subir, atravesarlas y verlas desde arriba"},
                cloud_height, FloatRange{0.0f, 12000.0f, 10.0f, "%.0f m"});
        v.field({"cloud_thickness", "Grosor (m)", "Cuanto pueden crecer hacia arriba desde la base"}, cloud_thickness,
                FloatRange{100.0f, 12000.0f, 10.0f, "%.0f m"});
        // La cima que resulta. No se guarda: es la base mas el grosor.
        if (!v.wantsAllFields()) {
            float top = cloud_height + cloud_thickness;
            if (v.field({"cloud_top", "Altura de la cima (m)",
                         "Hasta donde llegan las torres: la base mas el grosor. Al cambiarla cambia el grosor"},
                        top, FloatRange{100.0f, 24000.0f, 10.0f, "%.0f m"})) {
                cloud_thickness = std::clamp(top - cloud_height, 100.0f, 12000.0f);
            }
        }
        v.field({"wind_speed", "Viento", "Velocidad a la que se mueven"}, wind_speed,
                FloatRange{0.0f, 60.0f, 0.1f, "%.1f m/s"});
        v.field({"wind_direction", "Direccion del viento"}, wind_direction, FloatRange{0.0f, 360.0f, 1.0f, "%.0f grados"});
        v.field({"cloud_shadows", "Sombras en el suelo", "Las nubes tapan el sol: sus sombras recorren el terreno"},
                cloud_shadows);
        if (v.wantsAllFields() || cloud_shadows) {
            v.field({"cloud_shadow_strength", "Fuerza de las sombras"}, cloud_shadow_strength,
                    FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        }
    }
    v.field({"time_of_day", "Hora del dia", "Sin luz direccional ni HDR: posicion del sol"},
            time_of_day, FloatRange{0.0f, 24.0f, 0.05f, "%.2f h", true});
    v.field({"day_cycle", "Ciclo de dia"}, day_cycle);

    // --- Color del cielo ---
    const bool all = v.wantsAllFields();
    if (v.beginGroup("Color del cielo", color_mode != SkyColorMode::Physical)) {
        static constexpr std::array<const char*, 3> kColorModes = {"Fisico", "Degradado", "Degradado por paradas"};
        enumField(v, {"color_mode", "Modo",
                      "Fisico: dispersion atmosferica (por defecto). Degradado: cenit, horizonte y suelo. "
                      "Degradado por paradas: colores por altura. Sin HDR; tambien tiñe la niebla, los reflejos "
                      "y la luz ambiente"},
                  color_mode, kColorModes);
        const bool custom = color_mode != SkyColorMode::Physical;
        if (all || color_mode == SkyColorMode::Gradient) {
            v.field({"zenith_color", "Cenit", "Color de arriba del todo"}, zenith_color, Vec3Kind::Color);
            v.field({"horizon_color", "Horizonte", "Color en la linea del horizonte"}, horizon_color, Vec3Kind::Color);
            v.field({"ground_color", "Suelo", "Color bajo el horizonte (donde no hay terreno)"}, ground_color,
                    Vec3Kind::Color);
            v.field({"gradient_curve", "Curva", "1 = mezcla lineal; mas = la franja del horizonte es mas fina"},
                    gradient_curve, FloatRange{0.1f, 16.0f, 0.05f, "%.2f"});
        }
        if (all || color_mode == SkyColorMode::GradientStops) {
            listField(v, {"gradient", "Paradas", "Color por altura (grados: -90 abajo, 0 horizonte, 90 cenit). Hasta 8"},
                      gradient, [](SkyGradientStop& s, PropertyVisitor& item) {
                          item.field({"elevation", "Altura", "Grados sobre el horizonte"}, s.elevation,
                                     FloatRange{-90.0f, 90.0f, 0.5f, "%.1f grados"});
                          item.field({"color", "Color"}, s.color, Vec3Kind::Color);
                      });
        }
        if (all || custom) {
            v.field({"sky_intensity", "Intensidad", "Brillo de los colores (1 = parecido al cielo fisico de dia)"},
                    sky_intensity, FloatRange{0.0f, 16.0f, 0.01f, "%.2f"});
            v.field({"color_blend", "Mezcla", "0 = cielo fisico, 1 = solo los colores"}, color_blend,
                    FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
            v.field({"sun_halo", "Halo del sol", "Brillo alrededor del sol sobre el degradado (0 = sin halo)"},
                    sun_halo, FloatRange{0.0f, 8.0f, 0.01f, "%.2f"});
        }
        v.field({"sun_tint", "Tinte del sol", "Color del disco solar y su halo (blanco = sin cambio)"}, sun_tint,
                Vec3Kind::Color);
        if (all || color_mode == SkyColorMode::Gradient) {
            v.field({"time_colors", "Colores por hora",
                     "Los colores de arriba son el dia; al bajar el sol se mezclan con los del atardecer y de "
                     "noche con los de la noche"},
                    time_colors);
            if (all || time_colors) {
                v.field({"sunset_zenith_color", "Atardecer: cenit"}, sunset_zenith_color, Vec3Kind::Color);
                v.field({"sunset_horizon_color", "Atardecer: horizonte"}, sunset_horizon_color, Vec3Kind::Color);
                v.field({"sunset_ground_color", "Atardecer: suelo"}, sunset_ground_color, Vec3Kind::Color);
                v.field({"night_zenith_color", "Noche: cenit"}, night_zenith_color, Vec3Kind::Color);
                v.field({"night_horizon_color", "Noche: horizonte"}, night_horizon_color, Vec3Kind::Color);
                v.field({"night_ground_color", "Noche: suelo"}, night_ground_color, Vec3Kind::Color);
            }
        }
        v.endGroup();
    }
}

void Weather::reflect(PropertyVisitor& v) {
    v.field({"rain", "Lluvia"}, rain);
    v.field({"wetness", "Humedad"}, wetness, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"puddles", "Charcos"}, puddles, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"flood", "Zona inundada"}, flood);
    if (v.wantsAllFields() || flood) {
        v.field({"flood_center", "Centro (x, z)"}, flood_center);
        v.field({"flood_radii", "Radios (x, z)"}, flood_radii);
    }
}

void Decal::reflect(PropertyVisitor& v) {
    static constexpr std::array<const char*, 3> kTypes = {"Estampa", "Charco", "Humedad"};
    enumField(v, {"type", "Tipo"}, type, kTypes);
    const bool all = v.wantsAllFields();
    v.field({"texture", "Textura", "Imagen dentro de Assets/ (PNG, JPG, TGA); vacia = solo color o forma"},
            texture);
    v.field({"color", "Color"}, color, Vec3Kind::Color);
    v.field({"opacity", "Opacidad"}, opacity, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    if (all || type != DecalType::Stamp) {
        v.field({"amount", type == DecalType::Wet ? "Humedad" : "Nivel del agua"}, amount,
                FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"follow_rain", "Solo con lluvia", "Aparece con la lluvia global y crece con sus charcos"},
                follow_rain);
    }
    if (all || type == DecalType::Stamp) {
        v.field({"roughness", "Rugosidad"}, roughness, FloatRange{0.04f, 1.0f, 0.01f, "%.2f", true});
        v.field({"roughness_amount", "Sustituir material", "Cuanto cambia la rugosidad/metalicidad de debajo"},
                roughness_amount, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"metallic", "Metalicidad"}, metallic, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        // Canales opcionales (atlas de decals): relieve, ORM y emision.
        v.field({"normal_texture", "Normal map",
                 "Imagen dentro de Assets/; verde hacia arriba (OpenGL/glTF). Vacia = sin relieve"},
                normal_texture);
        v.field({"normal_strength", "Fuerza del relieve", "Negativa: verde invertido (normal maps de DirectX)"},
                normal_strength, FloatRange{-4.0f, 4.0f, 0.01f, "%.2f", true});
        v.field({"orm_texture", "ORM",
                 "Imagen dentro de Assets/: R oclusion, G rugosidad, B metalicidad. Sustituye a Rugosidad y "
                 "Metalicidad. Vacia = las de arriba"},
                orm_texture);
        v.field({"emission_texture", "Emision (imagen)",
                 "Imagen dentro de Assets/. Vacia = emite el color de la estampa"},
                emission_texture);
        v.field({"emission_color", "Color de emision"}, emission_color, Vec3Kind::Color);
        v.field({"emission_intensity", "Intensidad de emision", "0 = sin emision"}, emission_intensity,
                FloatRange{0.0f, 100.0f, 0.05f, "%.2f", true});
    }
    v.field({"edge_softness", "Borde suave"}, edge_softness, FloatRange{0.0f, 0.5f, 0.01f, "%.2f", true});
    v.field({"max_angle", "Angulo maximo", "No pinta superficies mas inclinadas respecto al eje"}, max_angle,
            FloatRange{1.0f, 90.0f, 0.5f, "%.0f grados", true});
    v.layerMask({"render_layers", "Capas de render",
                 "Las camaras lo dibujan si su Culling Mask incluye alguna de sus capas (nombres: capas del proyecto)"},
                render_layers);
}

void Profiler::reflect(PropertyVisitor& v) {
    v.field({"show_fps", "FPS", "Fotogramas por segundo (media y el peor del ultimo medio segundo)"}, show_fps);
    v.field({"show_cpu", "CPU", "Milisegundos de trabajo de la CPU por frame y % de CPU del proceso"}, show_cpu);
    v.field({"show_gpu", "GPU", "Milisegundos de la GPU por frame (medidos en la GPU) y % ocupada"}, show_gpu);
    v.field({"show_memory", "Memoria", "RAM que usa el juego"}, show_memory);
    v.field({"show_graph", "Grafica", "Tiempo de cada frame (la linea es 60 FPS)"}, show_graph);
    static constexpr std::array<const char*, 4> kCorners = {"Arriba derecha", "Arriba izquierda", "Abajo derecha",
                                                            "Abajo izquierda"};
    enumField(v, {"corner", "Esquina"}, corner, kCorners);
    v.field({"scale", "Tamano"}, scale, FloatRange{0.5f, 3.0f, 0.05f, "%.2f"});
    v.field({"opacity", "Opacidad del fondo"}, opacity, FloatRange{0.0f, 1.0f, 0.01f, "%.2f"});
}

float PostProcessing::influence(const core::Mat4& world, const core::Vec3& point) const {
    const float w = std::clamp(weight, 0.0f, 1.0f);
    if (isGlobal() || w <= 0.0f) return w;
    float outside = 0.0f;  // metros de `point` a la forma (0 = dentro)
    if (shape == PostVolumeShape::Sphere) {
        const core::Vec3 center{world.m[3][0], world.m[3][1], world.m[3][2]};
        outside = std::max(core::length(point - center) - radius * maxAxisScale(world), 0.0f);
    } else {
        // Caja: el punto mas cercano en el espacio de la entidad, de vuelta
        // al mundo (asi la distancia es en metros aunque este escalada).
        const core::Vec3 local = transformPoint(core::inverse(world), point);
        const core::Vec3 half = size * 0.5f;
        const core::Vec3 clamped{std::clamp(local.x, -half.x, half.x), std::clamp(local.y, -half.y, half.y),
                                 std::clamp(local.z, -half.z, half.z)};
        outside = core::length(transformPoint(world, clamped) - point);
    }
    if (outside <= 0.0f) return w;
    if (blend_distance <= 1e-4f) return 0.0f;
    const float x = std::clamp(1.0f - outside / blend_distance, 0.0f, 1.0f);
    return w * x * x * (3.0f - 2.0f * x);  // suave al entrar y al salir
}

namespace {
float lerpf(float a, float b, float t) { return a + (b - a) * t; }
core::Vec3 lerpv(const core::Vec3& a, const core::Vec3& b, float t) { return a + (b - a) * t; }
}  // namespace

void blendPostProcess(gfx::PostProcessSettings& o, const gfx::PostProcessSettings& v, float t, std::uint32_t mask) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (t <= 0.0f) return;
    const bool flip = t >= 0.5f;
    const auto f = [&](float& a, float b) { a = lerpf(a, b, t); };
    const auto c = [&](core::Vec3& a, const core::Vec3& b) { a = lerpv(a, b, t); };
    const auto b = [&](bool& a, bool bv) {
        if (flip) a = bv;
    };
    if (mask & kPostExposure) {
        b(o.auto_exposure, v.auto_exposure);
        f(o.exposure_compensation, v.exposure_compensation);
        f(o.manual_exposure, v.manual_exposure);
        f(o.min_ev, v.min_ev);
        f(o.max_ev, v.max_ev);
        f(o.adaptation_speed_up, v.adaptation_speed_up);
        f(o.adaptation_speed_down, v.adaptation_speed_down);
        f(o.night_vision, v.night_vision);
    }
    if ((mask & kPostTonemapping) && flip) o.tonemapper = v.tonemapper;
    if (mask & kPostBloom) {
        // Encender o apagar el bloom tambien es gradual: la intensidad va
        // desde/hacia 0.
        const float from = o.bloom ? o.bloom_intensity : 0.0f;
        const float to = v.bloom ? v.bloom_intensity : 0.0f;
        o.bloom_intensity = lerpf(from, to, t);
        o.bloom = o.bloom_intensity > 0.0f;
        f(o.bloom_threshold, v.bloom_threshold);
        f(o.bloom_scatter, v.bloom_scatter);
        c(o.bloom_tint, v.bloom_tint);
    }
    if (mask & kPostColor) {
        f(o.temperature, v.temperature);
        f(o.tint, v.tint);
        f(o.contrast, v.contrast);
        f(o.saturation, v.saturation);
        f(o.vibrance, v.vibrance);
        c(o.color_filter, v.color_filter);
        c(o.lift, v.lift);
        c(o.gamma, v.gamma);
        c(o.gain, v.gain);
        // LUT .cube: la intensidad va desde/hacia 0 si uno de los dos no tiene
        // LUT; la ruta cambia a mitad (o al momento si antes no habia).
        const float lut_from = o.color_lut.empty() ? 0.0f : o.color_lut_intensity;
        const float lut_to = v.color_lut.empty() ? 0.0f : v.color_lut_intensity;
        // (Revision) Entre dos LUT distintas, la primera baja a 0 hasta la
        // mitad y la otra sube desde 0 (antes la ruta cambiaba a mitad con la
        // intensidad alta: un salto de color al cruzar el volumen).
        const bool two_luts = !o.color_lut.empty() && !v.color_lut.empty() && o.color_lut != v.color_lut;
        if (o.color_lut.empty() || (!v.color_lut.empty() && flip)) o.color_lut = v.color_lut;
        if (two_luts) {
            o.color_lut_intensity = flip ? lut_to * (2.0f * t - 1.0f) : lut_from * (1.0f - 2.0f * t);
        } else {
            o.color_lut_intensity = lerpf(lut_from, lut_to, t);
        }
    }
    if (mask & kPostVignette) {
        const float from = o.vignette ? o.vignette_intensity : 0.0f;
        const float to = v.vignette ? v.vignette_intensity : 0.0f;
        o.vignette_intensity = lerpf(from, to, t);
        o.vignette = o.vignette_intensity > 0.0f;
        f(o.vignette_smoothness, v.vignette_smoothness);
        c(o.vignette_color, v.vignette_color);
    }
    if (mask & kPostLens) {
        f(o.chromatic_aberration, v.chromatic_aberration);
        f(o.film_grain, v.film_grain);
        f(o.lens_distortion, v.lens_distortion);
        f(o.lens_flare, v.lens_flare);
        b(o.rain_on_lens, v.rain_on_lens);
        f(o.rain_on_lens_amount, v.rain_on_lens_amount);
    }
    if (mask & kPostMotionBlur) {
        // Se funde por la intensidad (desde/hacia 0).
        const float from = o.motion_blur ? o.motion_blur_intensity : 0.0f;
        const float to = v.motion_blur ? v.motion_blur_intensity : 0.0f;
        o.motion_blur_intensity = lerpf(from, to, t);
        o.motion_blur = o.motion_blur_intensity > 0.0f;
        f(o.motion_blur_max, v.motion_blur_max);
    }
    if (mask & kPostDepthOfField) {
        b(o.depth_of_field, v.depth_of_field);
        b(o.dof_auto_focus, v.dof_auto_focus);
        f(o.dof_focus_distance, v.dof_focus_distance);
        f(o.dof_focus_speed, v.dof_focus_speed);
        f(o.dof_aperture, v.dof_aperture);
        f(o.dof_focal_length, v.dof_focal_length);
    }
    if (mask & kPostLightShafts) {
        const float from = o.light_shafts ? o.light_shaft_intensity : 0.0f;
        const float to = v.light_shafts ? v.light_shaft_intensity : 0.0f;
        o.light_shaft_intensity = lerpf(from, to, t);
        o.light_shafts = o.light_shaft_intensity > 0.0f;
    }
    if (mask & kPostAntialiasing) {
        b(o.fxaa, v.fxaa);
        f(o.sharpen, v.sharpen);
    }
    if (mask & kPostEffects) {
        b(o.ambient_occlusion, v.ambient_occlusion);
        b(o.global_illumination, v.global_illumination);
        b(o.reflections, v.reflections);
        b(o.contact_shadows, v.contact_shadows);
        f(o.contact_shadow_length, v.contact_shadow_length);
        f(o.contact_shadow_distance, v.contact_shadow_distance);
        // La luz volumetrica se funde por la densidad del polvo; encendida sin
        // polvo tambien vale (ilumina la niebla y los volumenes de niebla).
        const float from = o.volumetric_light ? o.volumetric_density : 0.0f;
        const float to = v.volumetric_light ? v.volumetric_density : 0.0f;
        o.volumetric_density = lerpf(from, to, t);
        o.volumetric_light = (o.volumetric_light && t < 1.0f) || (v.volumetric_light && t > 0.0f);
        f(o.volumetric_anisotropy, v.volumetric_anisotropy);
        f(o.volumetric_min_distance, v.volumetric_min_distance);
        f(o.volumetric_max_distance, v.volumetric_max_distance);
        f(o.fog_density, v.fog_density);
        f(o.fog_height_falloff, v.fog_height_falloff);
        f(o.fog_min_distance, v.fog_min_distance);
        // 0 = sin limite: no se mezcla con un numero (de 0 a 500 pasaria por
        // una niebla cortada a 10 m). Se toma el del volumen al cruzar la mitad.
        if ((o.fog_max_distance > 0.0f) == (v.fog_max_distance > 0.0f)) {
            f(o.fog_max_distance, v.fog_max_distance);
        } else if (t >= 0.5f) {
            o.fog_max_distance = v.fog_max_distance;
        }
        f(o.fog_base_height, v.fog_base_height);
        f(o.fog_banks, v.fog_banks);
        f(o.fog_bank_size, v.fog_bank_size);
        c(o.fog_wind, v.fog_wind);
        c(o.fog_color, v.fog_color);
        f(o.fog_anisotropy, v.fog_anisotropy);
        f(o.fog_sky, v.fog_sky);
        f(o.fog_volume_distance, v.fog_volume_distance);
    }
    if (mask & kPostPerformance) {
        b(o.lods, v.lods);
        f(o.lod_pixel_error, v.lod_pixel_error);
    }
    if (mask & kPostPhysical) {
        b(o.physical_sun, v.physical_sun);
        b(o.physical_sky, v.physical_sky);
        f(o.aerial_perspective, v.aerial_perspective);
        f(o.exposure_adaptation, v.exposure_adaptation);
    }
    // --- Pipeline PSX ---
    gfx::PsxPostSettings& p = o.psx;
    const gfx::PsxPostSettings& q = v.psx;
    if (mask & kPostPsxColor) {
        b(p.scene_grading, q.scene_grading);
        f(p.brightness, q.brightness);
        f(p.contrast, q.contrast);
        f(p.saturation, q.saturation);
        f(p.gamma, q.gamma);
        c(p.tint, q.tint);
        f(p.duotone, q.duotone);
        c(p.duotone_dark, q.duotone_dark);
        c(p.duotone_light, q.duotone_light);
        f(p.bloom, q.bloom);
        f(p.bloom_threshold, q.bloom_threshold);
        f(p.vignette, q.vignette);
        c(p.vignette_color, q.vignette_color);
    }
    if (mask & kPostPsxImage) {
        f(p.noise, q.noise);
        f(p.fringe, q.fringe);
        f(p.vhs, q.vhs);
        b(p.interlace, q.interlace);
        if (flip) p.frame_rate = q.frame_rate;
        f(p.ghosting, q.ghosting);
        f(p.wave, q.wave);
        f(p.wave_length, q.wave_length);
        f(p.wave_speed, q.wave_speed);
    }
    if (mask & kPostPsxFade) {
        p.mosaic = static_cast<std::int32_t>(std::lround(lerpf(static_cast<float>(p.mosaic), static_cast<float>(q.mosaic), t)));
        f(p.fade, q.fade);
        c(p.fade_color, q.fade_color);
    }
    if (mask & kPostPsxAir) {
        // La niebla de la escena entra y sale poco a poco sobre la del proyecto
        // (own_fog_weight) y sus numeros son los de quien la tiene: mezclarlos con
        // los de un volumen sin niebla propia la moveria al entrar.
        const float from = p.own_fog ? p.own_fog_weight : 0.0f;
        const float to = q.own_fog ? 1.0f : 0.0f;
        const float weight = lerpf(from, to, t);
        const float share = weight > 1e-4f ? to * t / weight : 0.0f;
        const auto sky = [](const gfx::PsxPostSettings& s) {
            return s.fog_sky_weight >= 0.0f ? s.fog_sky_weight : s.fog_sky_color ? 1.0f : 0.0f;
        };
        p.fog_sky_weight = lerpf(sky(p), sky(q), share);
        p.fog_sky_color = p.fog_sky_weight >= 0.5f;
        p.fog = lerpf(p.fog, q.fog, share);
        p.fog_start = lerpf(p.fog_start, q.fog_start, share);
        p.fog_end = lerpf(p.fog_end, q.fog_end, share);
        p.fog_color = lerpv(p.fog_color, q.fog_color, share);
        p.own_fog_weight = weight;
        p.own_fog = weight > 1e-4f;
        f(p.ambient, q.ambient);
    }
}

void ProceduralAnimation::reflect(PropertyVisitor& v) {
    v.field({"enabled", "Activada"}, enabled);
    if (v.beginGroup("Huesos con muelle")) {
        listField(v, {"springs", "Cadenas", "Pelo, colas, capas, antenas: el hueso raiz y todos sus hijos se mueven con inercia"},
                  springs, [](SpringBoneChain& s, PropertyVisitor& item) {
                      item.field({"bone", "Hueso raiz"}, s.bone);
                      item.field({"stiffness", "Rigidez"}, s.stiffness, FloatRange{0.0f, 400.0f, 0.5f, "%.1f"});
                      item.field({"damping", "Amortiguacion"}, s.damping, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                      item.field({"gravity", "Gravedad"}, s.gravity, FloatRange{0.0f, 30.0f, 0.1f, "%.1f m/s2"});
                      item.field({"radius", "Grosor"}, s.radius, FloatRange{0.0f, 1.0f, 0.005f, "%.3f m"});
                  });
        v.field({"body_colliders", "Chocar con el cuerpo", "No atraviesan la cabeza, el pecho ni la cadera (humanoides)"},
                body_colliders);
        v.endGroup();
    }
    if (v.beginGroup("Patas", false)) {
        listField(v, {"legs", "Patas", "Cada pie se queda en el suelo y da un paso cuando el cuerpo se aleja"}, legs,
                  [](ProceduralLeg& l, PropertyVisitor& item) {
                      item.field({"bone", "Pie"}, l.bone);
                      item.field({"group", "Grupo", "Las patas de un grupo pisan a la vez y se turnan con el otro (-1 = automatico)"},
                                 l.group, -1, 7);
                  });
        v.field({"step_distance", "Largo del paso"}, step_distance, FloatRange{0.01f, 5.0f, 0.01f, "%.2f m"});
        v.field({"step_height", "Altura del paso"}, step_height, FloatRange{0.0f, 2.0f, 0.01f, "%.2f m"});
        v.field({"step_duration", "Duracion del paso"}, step_duration, FloatRange{0.02f, 2.0f, 0.01f, "%.2f s"});
        v.field({"step_overshoot", "Adelantar el pie", "Segun la velocidad (0 = pisa donde estaba)"}, step_overshoot,
                FloatRange{0.0f, 1.5f, 0.01f, "%.2f", true});
        v.field({"adjust_body", "Mover el cuerpo", "Sube, baja y se inclina con el suelo que pisan las patas"}, adjust_body);
        v.field({"body_weight", "Peso del cuerpo"}, body_weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.endGroup();
    }
    if (v.beginGroup("Capas", false)) {
        v.field({"breathing", "Respirar", "El pecho sube y baja (humanoides)"}, breathing);
        v.field({"breath_rate", "Respiraciones por minuto"}, breath_rate, FloatRange{1.0f, 60.0f, 0.5f, "%.1f"});
        v.field({"breath_amount", "Cuanto"}, breath_amount, FloatRange{0.0f, 15.0f, 0.1f, "%.1f grados"});
        v.field({"lean", "Inclinarse", "Al acelerar, frenar o girar la columna se inclina (humanoides)"}, lean);
        v.field({"lean_amount", "Inclinacion maxima"}, lean_amount, FloatRange{0.0f, 45.0f, 0.5f, "%.1f grados"});
        listField(v, {"noise", "Ruido en huesos", "Balanceo suave: antenas, colas, respiracion de criaturas"}, noise,
                  [](ProceduralNoise& n, PropertyVisitor& item) {
                      item.field({"bone", "Hueso"}, n.bone);
                      item.field({"amplitude", "Amplitud"}, n.amplitude, FloatRange{0.0f, 90.0f, 0.1f, "%.1f grados"});
                      item.field({"frequency", "Frecuencia"}, n.frequency, FloatRange{0.01f, 10.0f, 0.01f, "%.2f Hz"});
                  });
        v.endGroup();
    }
}

void InverseKinematics::reflect(PropertyVisitor& v) {
    v.field({"enabled", "Activada"}, enabled);
    const auto limb = [&](const char* group, const char* key, IKLimb& l) {
        if (!v.beginGroup(group, false)) return;
        const std::string k(key);
        v.entity({(k + "_target").c_str(), "Objetivo", "Entidad a la que llega (arrastrala desde la Jerarquia)"}, l.target);
        v.entity({(k + "_hint").c_str(), "Codo / rodilla hacia", "Entidad hacia la que se dobla (opcional)"}, l.hint);
        v.field({(k + "_weight").c_str(), "Peso"}, l.weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({(k + "_rotation").c_str(), "Copiar giro", "La mano o el pie gira como el objetivo"}, l.match_rotation);
        v.field({(k + "_use_position").c_str(), "Usar un punto", "El objetivo es un punto del mundo (scripts: setIKTarget con un Vec3)"},
                l.use_position);
        if (v.wantsAllFields() || l.use_position) {
            v.field({(k + "_position").c_str(), "Punto"}, l.position, Vec3Kind::Position);
        }
        v.endGroup();
    };
    limb("Mano izquierda", "left_hand", left_hand);
    limb("Mano derecha", "right_hand", right_hand);
    limb("Pie izquierdo", "left_foot", left_foot);
    limb("Pie derecho", "right_foot", right_foot);
    if (v.beginGroup("Mirar", false)) {
        v.entity({"look_at", "Mirar a", "La cabeza sigue a esta entidad"}, look_at);
        v.field({"look_weight", "Peso"}, look_weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"look_max_angle", "Angulo maximo"}, look_max_angle, FloatRange{0.0f, 180.0f, 1.0f, "%.0f grados"});
        v.field({"look_bone", "Hueso que mira", "Vacio = la cabeza (humanoide o animal detectado)"}, look_bone);
        v.field({"look_chain", "Huesos del cuello", "Cuantos huesos hacia arriba reparten el giro (cuellos largos)"},
                look_chain, 1, 12);
        v.field({"look_use_position", "Mirar a un punto"}, look_use_position);
        if (v.wantsAllFields() || look_use_position) {
            v.field({"look_position", "Punto"}, look_position, Vec3Kind::Position);
        }
        v.endGroup();
    }
    if (v.beginGroup("Pies en el suelo")) {
        v.field({"foot_grounding", "Activado", "Cada pie se apoya en el suelo que tiene debajo (escaleras, pendientes)"},
                foot_grounding);
        v.field({"grounding_weight", "Peso"}, grounding_weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"max_step", "Escalon maximo"}, max_step, FloatRange{0.0f, 2.0f, 0.01f, "%.2f m"});
        v.field({"align_feet", "Inclinar el pie", "El pie sigue la pendiente del suelo"}, align_feet);
        v.field({"foot_locking", "Bloquear pies",
                 "Anti-patinaje: el pie apoyado se queda clavado hasta que la animacion lo levanta"},
                foot_locking);
        if (v.wantsAllFields() || foot_locking) {
            v.field({"foot_lock_speed", "Velocidad de apoyo", "Un pie abajo y mas lento que esto se clava (m/s)"},
                    foot_lock_speed, FloatRange{0.05f, 3.0f, 0.01f, "%.2f m/s"});
            v.field({"foot_lock_release", "Soltar a", "Se suelta si la pierna tendria que estirarse mas (m)"},
                    foot_lock_release, FloatRange{0.05f, 1.0f, 0.01f, "%.2f m"});
        }
        v.field({"align_body", "Inclinar el cuerpo", "Animales: el cuerpo sigue la pendiente bajo sus patas (cadenas con suelo)"},
                align_body);
        v.field({"body_align_weight", "Peso del cuerpo"}, body_align_weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.endGroup();
    }
    listField(v, {"chains", "Cadenas (animales y otros esqueletos)",
                  "Patas, cuellos, colas: el hueso final y cuantos huesos por encima se doblan. Con suelo, el pie se apoya "
                  "en lo que tiene debajo"},
              chains, [](IKChain& c, PropertyVisitor& item) {
                  item.field({"bone", "Hueso final"}, c.bone);
                  item.field({"length", "Huesos", "2 = muslo y espinilla; 3 = patas de perro o caballo; mas = cuellos y colas"},
                             c.length, 1, 16);
                  item.field({"ground", "Al suelo", "El objetivo es el suelo bajo el pie (Pies en el suelo)"}, c.ground);
                  item.entity({"target", "Objetivo"}, c.target);
                  item.entity({"hint", "Doblar hacia"}, c.hint);
                  item.field({"weight", "Peso"}, c.weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                  item.field({"match_rotation", "Copiar giro"}, c.match_rotation);
                  item.field({"use_position", "Usar un punto"}, c.use_position);
                  item.field({"position", "Punto"}, c.position, Vec3Kind::Position);
              });
}

void Skeleton::reflect(PropertyVisitor& v) {
    v.field({"show_bones", "Ver huesos", "Dibuja el esqueleto en la Escena (tambien en Play)"}, show_bones);
    v.field({"show_names", "Ver nombres"}, show_names);
    v.field({"bone_size", "Grosor"}, bone_size, FloatRange{0.1f, 5.0f, 0.01f, "%.2f"});
    v.field({"selected", "Hueso resaltado"}, selected);
    listField(v, {"bones", "Huesos movidos", "Giro, desplazamiento y escala encima de la animacion"}, bones,
              [](BoneOverride& b, PropertyVisitor& item) {
                  item.field({"bone", "Hueso"}, b.bone);
                  item.field({"rotation", "Giro"}, b.rotation, Vec3Kind::Euler);
                  item.field({"position", "Desplazamiento"}, b.position, Vec3Kind::Position);
                  item.field({"scale", "Escala"}, b.scale, Vec3Kind::Scale);
                  item.field({"weight", "Peso"}, b.weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
              });
}

void BoneSocket::reflect(PropertyVisitor& v) {
    v.field({"bone", "Hueso", "Nombre del hueso del modelo de un antepasado (o hermano)"}, bone);
    static constexpr std::array<const char*, 2> kModes = {"Seguir al hueso", "Mover el hueso"};
    enumField(v, {"mode", "Modo", "Seguir: la entidad va con el hueso. Mover: el hueso sigue a la entidad"}, mode, kModes);
    v.field({"position", "Desplazamiento", "En los ejes del hueso"}, position, Vec3Kind::Position);
    v.field({"rotation", "Giro"}, rotation, Vec3Kind::Euler);
    if (v.wantsAllFields() || mode == SocketMode::Drive) {
        v.field({"drive_position", "Mover tambien la posicion"}, drive_position);
        v.field({"weight", "Peso"}, weight, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    }
    // Solo se escribe si esta puesto: los sockets de antes se guardan igual y
    // sus instancias no ganan un cambio propio por una clave nueva.
    if (bone_object || dynamic_cast<detail::JsonWriter*>(&v) == nullptr) {
        v.field({"bone_object", "Hueso del esqueleto", "Objeto de un hueso del modelo (Huesos como objetos)"}, bone_object);
    }
}

void PhysBones::reflect(PropertyVisitor& v) {
    v.field({"enabled", "Activados"}, enabled);
    listField(v, {"chains", "Cadenas", "Cada una: un hueso raiz y todos sus hijos (pelo, cola, orejas, falda)"}, chains,
              [](PhysBoneChain& c, PropertyVisitor& item) {
                  item.field({"bone", "Hueso raiz"}, c.bone);
                  item.field({"ignore", "Ignorar", "Huesos que no se mueven (separados por comas)"}, c.ignore);
                  item.field({"pull", "Pull", "Cuanto vuelve a la pose animada"}, c.pull, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                  item.field({"spring", "Spring", "Rebote: cuanto conserva la velocidad"}, c.spring,
                             FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                  item.field({"stiffness", "Stiffness", "Rigidez: se queda en la direccion animada"}, c.stiffness,
                             FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                  item.field({"gravity", "Gravedad"}, c.gravity, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                  item.field({"gravity_falloff", "Gravity falloff", "Menos peso cuando ya cuelga en la animacion"},
                             c.gravity_falloff, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                  item.field({"immobile", "Immobile", "1 = se mueve rigido con el personaje; 0 = se queda atras"}, c.immobile,
                             FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
                  item.field({"max_angle", "Angulo maximo", "0 = libre"}, c.max_angle, FloatRange{0.0f, 180.0f, 1.0f, "%.0f grados"});
                  item.field({"radius", "Radio"}, c.radius, FloatRange{0.0f, 1.0f, 0.001f, "%.3f m"});
                  item.field({"radius_tip", "Radio en la punta", "< 0 = igual que el radio"}, c.radius_tip,
                             FloatRange{-1.0f, 1.0f, 0.001f, "%.3f m"});
                  item.field({"end_length", "Punta extra", "Largo extra tras el ultimo hueso (fraccion) para que tambien se mueva"},
                             c.end_length, FloatRange{0.0f, 2.0f, 0.01f, "%.2f"});
                  item.field({"collide", "Chocar"}, c.collide);
              });
    listField(v, {"colliders", "Colliders", "Entidades con Phys Bone Collider. Vacio = todas las de la escena"}, colliders,
              [](Uuid& id, PropertyVisitor& item) { item.entity({"entity", "Collider"}, id); });
}

void PhysBoneCollider::reflect(PropertyVisitor& v) {
    static constexpr std::array<const char*, 3> kShapes = {"Esfera", "Capsula", "Plano"};
    enumField(v, {"shape", "Forma"}, shape, kShapes);
    if (v.wantsAllFields() || shape != PhysBoneColliderShape::Plane) {
        v.field({"radius", "Radio"}, radius, FloatRange{0.001f, 10.0f, 0.005f, "%.3f m"});
    }
    if (v.wantsAllFields() || shape == PhysBoneColliderShape::Capsule) {
        v.field({"height", "Alto", "Total, en el eje Y de la entidad"}, height, FloatRange{0.0f, 20.0f, 0.01f, "%.2f m"});
    }
    v.field({"offset", "Centro"}, offset, Vec3Kind::Position);
    if (v.wantsAllFields() || shape != PhysBoneColliderShape::Plane) {
        v.field({"inside", "Dentro", "Los huesos se quedan dentro de la forma en vez de fuera"}, inside);
    }
}

void Ragdoll::reflect(PropertyVisitor& v) {
    v.field({"active", "Activo", "Simulando: cae con la fisica (scripts: entity().setRagdoll(true))"}, active);
    v.field({"mass", "Masa total"}, mass, FloatRange{0.1f, 100000.0f, 0.5f, "%.1f kg"});
    v.field({"blend", "Peso", "Cuanto manda la fisica mientras esta activo"}, blend, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
    v.field({"blend_out", "Volver a la animacion", "Segundos de mezcla al apagarlo"}, blend_out,
            FloatRange{0.0f, 5.0f, 0.01f, "%.2f s"});
    v.field({"friction", "Friccion"}, friction, FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
    v.field({"damping", "Frenado", "Resistencia del aire"}, damping, FloatRange{0.0f, 2.0f, 0.01f, "%.2f"});
    v.field({"joint_friction", "Rigidez de las articulaciones"}, joint_friction, FloatRange{0.0f, 20.0f, 0.05f, "%.2f"});
    v.field({"follow_entity", "Mover la entidad", "La entidad va con el cuerpo (camaras y scripts que la siguen)"}, follow_entity);
    v.field({"inherit_velocity", "Heredar velocidad", "Cae con la velocidad que llevaba la animacion"}, inherit_velocity);
    listField(v, {"bones", "Huesos", "Vacio = automatico (humanoides y animales). Generar en el Inspector los rellena"}, bones,
              [](RagdollBoneSetting& b, PropertyVisitor& item) {
                  item.field({"bone", "Hueso"}, b.bone);
                  item.field({"radius", "Radio", "0 = automatico"}, b.radius, FloatRange{0.0f, 5.0f, 0.005f, "%.3f m"});
                  item.field({"length", "Largo", "0 = hasta el siguiente hueso"}, b.length, FloatRange{0.0f, 10.0f, 0.01f, "%.2f m"});
                  item.field({"mass", "Masa", "0 = reparto automatico"}, b.mass, FloatRange{0.0f, 10000.0f, 0.1f, "%.1f kg"});
                  item.field({"swing", "Doblar", "Grados que se puede doblar"}, b.swing, FloatRange{0.0f, 180.0f, 1.0f, "%.0f grados"});
                  item.field({"twist", "Girar", "Grados que puede girar sobre si mismo"}, b.twist,
                             FloatRange{0.0f, 180.0f, 1.0f, "%.0f grados"});
              });
}

// Las secciones del pipeline PSX (gfx::PsxPostSettings).
static void psxPostGroups(PropertyVisitor& v, gfx::PsxPostSettings& p,
                          const std::function<void(std::uint32_t, const char*)>& override_field) {
    const bool all = v.wantsAllFields();
    const FloatRange amount{0.0f, 1.0f, 0.01f, "%.2f", true};

    if (v.beginGroup("PSX: color")) {
        override_field(kPostPsxColor, "override_psx_color");
        v.field({"psx_scene_grading", "Sumar la gradacion del realista",
                 "Ademas de lo de aqui, la gradacion de color, la LUT y la vineta de esta escena con el pipeline realista. Sin "
                 "esto, el PSX solo usa lo suyo (la exposicion y el tonemapping son siempre los de la escena)"},
                p.scene_grading);
        v.field({"psx_brightness", "Brillo"}, p.brightness, FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
        v.field({"psx_contrast", "Contraste"}, p.contrast, FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
        v.field({"psx_saturation", "Saturacion", "0 = grises"}, p.saturation, FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
        v.field({"psx_gamma", "Gamma", "Los tonos medios: mas de 1, mas claros"}, p.gamma,
                FloatRange{0.3f, 3.0f, 0.01f, "%.2f", true});
        v.field({"psx_tint", "Tinte", "Multiplica la imagen"}, p.tint, Vec3Kind::Color);
        v.field({"psx_duotone", "A dos tintas",
                 "La imagen en grises, entre el color oscuro y el claro de abajo: un recuerdo, una foto vieja, una pantalla de "
                 "fosforo"},
                p.duotone, amount);
        if (all || p.duotone > 0.0f) {
            v.field({"psx_duotone_dark", "Tinta oscura"}, p.duotone_dark, Vec3Kind::Color);
            v.field({"psx_duotone_light", "Tinta clara"}, p.duotone_light, Vec3Kind::Color);
        }
        v.field({"psx_bloom", "Resplandor", "Lo brillante se sale de su sitio, en pixeles gordos"}, p.bloom, amount);
        if (all || p.bloom > 0.0f) {
            v.field({"psx_bloom_threshold", "Resplandor desde", "Lo claro que tiene que ser para brillar"}, p.bloom_threshold, amount);
        }
        v.field({"psx_vignette", "Vineta", "Con pocos bits sale a escalones, con su trama"}, p.vignette, amount);
        if (all || p.vignette > 0.0f) v.field({"psx_vignette_color", "Color de la vineta"}, p.vignette_color, Vec3Kind::Color);
        v.endGroup();
    }

    if (v.beginGroup("PSX: imagen y movimiento")) {
        override_field(kPostPsxImage, "override_psx_image");
        v.field({"psx_frame_rate", "Imagenes por segundo",
                 "0 = todas. Los juegos de entonces iban a 20 o 30: la imagen se queda quieta entre una y otra. El juego y su "
                 "interfaz siguen a su ritmo. En la vista de juego (o la de Escena si es la unica abierta)"},
                p.frame_rate, 0, 60);
        v.field({"psx_ghosting", "Estela", "Lo que queda de la imagen anterior: rastros al moverse"}, p.ghosting,
                FloatRange{0.0f, 0.95f, 0.01f, "%.2f", true});
        v.field({"psx_interlace", "Entrelazado", "Cada imagen solo renueva la mitad de las lineas, como el modo de 480"}, p.interlace);
        v.field({"psx_noise", "Ruido", "Por pixel de la imagen, no de la pantalla"}, p.noise, amount);
        v.field({"psx_fringe", "Separar colores", "Lo que se apartan el rojo y el azul, en pixeles de una imagen de 240 lineas"}, p.fringe,
                FloatRange{0.0f, 8.0f, 0.05f, "%.2f px", true});
        v.field({"psx_vhs", "Cinta de video", "Lineas que bailan, color corrido, ruido de cabezal y rayas de la cinta gastada"}, p.vhs,
                amount);
        v.field({"psx_wave", "Ondas", "Cada linea se corre de lado: bajo el agua, calor, mareo"}, p.wave,
                FloatRange{0.0f, 32.0f, 0.1f, "%.1f px", true});
        if (all || p.wave > 0.0f) {
            v.field({"psx_wave_length", "Largo de la onda"}, p.wave_length, FloatRange{2.0f, 480.0f, 1.0f, "%.0f lineas", true});
            v.field({"psx_wave_speed", "Velocidad de la onda"}, p.wave_speed, FloatRange{-4.0f, 4.0f, 0.01f, "%.2f /s", true});
        }
        v.endGroup();
    }

    if (v.beginGroup("PSX: transiciones")) {
        override_field(kPostPsxFade, "override_psx_fade");
        v.field({"psx_fade", "Fundido", "0 = la imagen; 1 = todo del color de abajo. Para los cambios de escena, desde un script"}, p.fade,
                amount);
        if (all || p.fade > 0.0f) v.field({"psx_fade_color", "Color del fundido"}, p.fade_color, Vec3Kind::Color);
        v.field({"psx_mosaic", "Mosaico", "Lado de los cuadros, en pixeles de una imagen de 240 lineas (1 = sin mosaico)"}, p.mosaic, 1, 64);
        v.endGroup();
    }

    if (v.beginGroup("PSX: niebla y ambiente")) {
        override_field(kPostPsxAir, "override_psx_air");
        v.field({"psx_own_fog", "Niebla propia",
                 "Esta escena (o este volumen) lleva su niebla en vez de la del proyecto: un pueblo cerrado, una cueva, un pasillo "
                 "a oscuras. Lo que tapa del todo no se dibuja"},
                p.own_fog);
        if (all || p.own_fog) {
            v.field({"psx_fog", "Niebla: cantidad"}, p.fog, amount);
            v.field({"psx_fog_start", "Niebla: desde"}, p.fog_start, FloatRange{0.0f, 5000.0f, 0.1f, "%.1f m"});
            v.field({"psx_fog_end", "Niebla: hasta"}, p.fog_end, FloatRange{0.0f, 5000.0f, 0.1f, "%.1f m"});
            v.field({"psx_fog_sky_color", "Niebla: del color del cielo",
                     "En cada direccion, el del cielo que tiene detras. Sin esto, del color de abajo, que tapa tambien el cielo"},
                    p.fog_sky_color);
            if (all || !p.fog_sky_color) v.field({"psx_fog_color", "Niebla: color"}, p.fog_color, Vec3Kind::Color);
        }
        v.field({"psx_ambient", "Luz del ambiente", "Multiplica la del proyecto: 0 = solo las luces y el sol"}, p.ambient,
                FloatRange{0.0f, 4.0f, 0.01f, "%.2f", true});
        v.endGroup();
    }
}

void PostProcessing::reflect(PropertyVisitor& v) {
    gfx::PostProcessSettings& s = settings;
    const bool all = v.wantsAllFields();

    if (v.beginGroup("Volumen")) {
        static constexpr std::array<const char*, 3> kShapes = {"Global", "Caja", "Esfera"};
        enumField(v, {"shape", "Forma", "Global: toda la escena. Caja o esfera: solo con la camara dentro"}, shape,
                  kShapes);
        v.field({"priority", "Prioridad", "Se mezclan de menor a mayor: el de mayor prioridad manda"}, priority, -100,
                100);
        v.field({"weight", "Peso", "Cuanto cuenta este volumen (0..1)"}, weight,
                FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        if (all || shape == PostVolumeShape::Box) {
            v.field({"size", "Tamano", "De la caja (lo escala tambien la entidad)"}, size, Vec3Kind::Scale);
        }
        if (all || shape == PostVolumeShape::Sphere) {
            v.field({"radius", "Radio"}, radius, FloatRange{0.01f, 10000.0f, 0.05f, "%.2f m"});
        }
        if (all || shape != PostVolumeShape::Global) {
            v.field({"blend_distance", "Distancia de mezcla",
                     "Metros fuera de la forma en los que la transicion empieza (0 = de golpe)"},
                    blend_distance, FloatRange{0.0f, 1000.0f, 0.05f, "%.2f m"});
        }
        v.endGroup();
    }
    // Un local solo cambia lo que sobrescribe: casilla al principio de cada
    // seccion (el global lo cambia todo).
    const bool local = shape != PostVolumeShape::Global;
    const auto override_field = [&](std::uint32_t bit, const char* key) {
        if (!all && !local) return;
        bool on = (overrides & bit) != 0;
        // Siempre se reescribe el bit: al leer una escena, el campo llega aqui.
        v.field({key, "Sobrescribir", "Este volumen cambia esta seccion; si no, sale de los globales"}, on);
        overrides = on ? (overrides | bit) : (overrides & ~bit);
    };
    // Cada pipeline tiene su post-procesado: el Inspector ensena el del que se
    // esta usando, que el otro no cambia nada en el. Se guardan los dos.
    const bool one = v.currentPipelineOnly();
    const bool psx_now = renderPipeline() == gfx::RenderPipeline::Psx;
    const bool realistic = !one || !psx_now;
    const bool psx = !one || psx_now;
    const bool graded = realistic || s.psx.scene_grading;

    if (v.beginGroup("Exposicion")) {
        override_field(kPostExposure, "override_exposure");
        v.field({"auto_exposure", "Automatica"}, s.auto_exposure);
        v.field({"exposure_compensation", "Compensacion"}, s.exposure_compensation,
                FloatRange{-6.0f, 6.0f, 0.05f, "%+.2f EV", true});
        if (all || !s.auto_exposure) {
            v.field({"manual_exposure", "Exposicion manual"}, s.manual_exposure,
                    FloatRange{0.0f, 64.0f, 0.01f, "%.3f"});
        }
        if (all || s.auto_exposure) {
            v.field({"min_ev", "EV minimo"}, s.min_ev, FloatRange{-16.0f, 16.0f, 0.1f, "%.1f"});
            v.field({"max_ev", "EV maximo"}, s.max_ev, FloatRange{-16.0f, 16.0f, 0.1f, "%.1f"});
            v.field({"adaptation_speed_up", "Adaptacion a mas luz"}, s.adaptation_speed_up,
                    FloatRange{0.01f, 20.0f, 0.05f, "%.2f /s"});
            v.field({"adaptation_speed_down", "Adaptacion a menos luz"}, s.adaptation_speed_down,
                    FloatRange{0.01f, 20.0f, 0.05f, "%.2f /s"});
        }
        v.field({"night_vision", "Vision nocturna",
                 "Como ve el ojo con poca luz (efecto Purkinje): la noche pierde el color y se vuelve gris "
                 "azulada; lo iluminado por farolas y antorchas lo conserva. 0 = apagada"},
                s.night_vision, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.endGroup();
    }

    if (v.beginGroup("Tonemapping")) {
        override_field(kPostTonemapping, "override_tonemapping");
        // (AgX y AgX Punchy al final: los indices de las escenas guardadas no cambian.)
        static constexpr std::array<const char*, 5> kTonemappers = {"PBR Neutral", "ACES", "Ninguno", "AgX",
                                                                    "AgX Punchy"};
        enumField(v,
                  {"tonemapper", "Modo",
                   "AgX es neutro y plano (para gradar encima); AgX Punchy le suma contraste y color y se expone como ACES: "
                   "el fotografico"},
                  s.tonemapper, kTonemappers);
        v.endGroup();
    }

    if (psx) psxPostGroups(v, s.psx, override_field);

    if (realistic && v.beginGroup("Bloom")) {
        override_field(kPostBloom, "override_bloom");
        v.field({"bloom", "Activado"}, s.bloom);
        if (all || s.bloom) {
            v.field({"bloom_intensity", "Intensidad"}, s.bloom_intensity,
                    FloatRange{0.0f, 1.0f, 0.005f, "%.3f", true});
            v.field({"bloom_threshold", "Umbral", "Luminancia desde la que brilla (0 = todo)"},
                    s.bloom_threshold, FloatRange{0.0f, 10.0f, 0.01f, "%.2f"});
            v.field({"bloom_scatter", "Dispersion"}, s.bloom_scatter,
                    FloatRange{0.5f, 2.0f, 0.01f, "%.2f", true});
            v.field({"bloom_tint", "Tinte"}, s.bloom_tint, Vec3Kind::Color);
        }
        v.endGroup();
    }

    if (graded && v.beginGroup("Gradacion de color")) {
        override_field(kPostColor, "override_color");
        v.field({"temperature", "Temperatura"}, s.temperature,
                FloatRange{-100.0f, 100.0f, 0.5f, "%.0f", true});
        v.field({"tint", "Tinte"}, s.tint, FloatRange{-100.0f, 100.0f, 0.5f, "%.0f", true});
        v.field({"contrast", "Contraste"}, s.contrast, FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
        v.field({"saturation", "Saturacion"}, s.saturation,
                FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
        v.field({"vibrance", "Viveza"}, s.vibrance, FloatRange{-1.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"color_filter", "Filtro de color"}, s.color_filter, Vec3Kind::ColorHdr);
        v.field({"lift", "Lift (sombras)"}, s.lift, Vec3Kind::ColorHdr);
        v.field({"gamma", "Gamma (medios)"}, s.gamma, Vec3Kind::ColorHdr);
        v.field({"gain", "Gain (luces)"}, s.gain, Vec3Kind::ColorHdr);
        v.field({"color_lut", "LUT (.cube)",
                 "Archivo .cube (DaVinci Resolve, Photoshop...) relativo a Assets, aplicado sobre la imagen ya "
                 "con el tono (en sRGB). Vacio = ninguna"},
                s.color_lut);
        if (all || !s.color_lut.empty()) {
            v.field({"color_lut_intensity", "Intensidad de la LUT", "0 = sin efecto, 1 = la LUT entera"},
                    s.color_lut_intensity, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        }
        v.endGroup();
    }

    if (graded && v.beginGroup("Vineta")) {
        override_field(kPostVignette, "override_vignette");
        v.field({"vignette", "Activada"}, s.vignette);
        if (all || s.vignette) {
            v.field({"vignette_intensity", "Intensidad"}, s.vignette_intensity,
                    FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
            v.field({"vignette_smoothness", "Suavidad"}, s.vignette_smoothness,
                    FloatRange{0.01f, 1.0f, 0.01f, "%.2f", true});
            v.field({"vignette_color", "Color"}, s.vignette_color, Vec3Kind::Color);
        }
        v.endGroup();
    }

    if (realistic && v.beginGroup("Lente")) {
        override_field(kPostLens, "override_lens");
        v.field({"chromatic_aberration", "Aberracion cromatica"}, s.chromatic_aberration,
                FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"film_grain", "Grano"}, s.film_grain, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"lens_distortion", "Distorsion", "Mas de 0: barril (gran angular); menos de 0: cojin (teleobjetivo)"},
                s.lens_distortion, FloatRange{-1.0f, 1.0f, 0.01f, "%.2f", true});
        v.field({"lens_flare", "Destellos del sol", "Reflejos del sol dentro de la lente (fantasmas, halo y estrella); "
                                                     "se apagan si algo tapa el sol"},
                s.lens_flare, FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
        v.field({"rain_on_lens", "Lluvia en la pantalla",
                 "Cuando llueve, la lente se moja: gotas que doblan la imagen, se juntan y resbalan. Bajo techo se seca"},
                s.rain_on_lens);
        if (all || s.rain_on_lens) {
            v.field({"rain_on_lens_amount", "Cantidad de gotas"}, s.rain_on_lens_amount,
                    FloatRange{0.0f, 2.0f, 0.01f, "%.2f", true});
        }
        v.endGroup();
    }

    if (realistic && v.beginGroup("Motion blur")) {
        override_field(kPostMotionBlur, "override_motion_blur");
        v.field({"motion_blur", "Activado", "Rastro de lo que se mueve (camara y objetos) mientras el obturador esta abierto"},
                s.motion_blur);
        if (all || s.motion_blur) {
            v.field({"motion_blur_intensity", "Intensidad",
                     "Fraccion del frame con el obturador abierto: 0.5 = 180 grados (cine), 1 = 360"},
                    s.motion_blur_intensity, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
            v.field({"motion_blur_max", "Rastro maximo", "Tope del rastro, en fraccion del alto de la pantalla"},
                    s.motion_blur_max, FloatRange{0.005f, 0.2f, 0.001f, "%.3f", true});
        }
        v.endGroup();
    }

    if (realistic && v.beginGroup("Profundidad de campo")) {
        override_field(kPostDepthOfField, "override_depth_of_field");
        v.field({"depth_of_field", "Activada", "Desenfoque de lo que esta fuera de la distancia de enfoque (bokeh), "
                                               "como una camara real"},
                s.depth_of_field);
        if (all || s.depth_of_field) {
            v.field({"dof_auto_focus", "Autoenfoque", "Enfoca lo que hay en el centro de la pantalla"}, s.dof_auto_focus);
            if (all || s.dof_auto_focus) {
                v.field({"dof_focus_speed", "Velocidad del autoenfoque",
                         "Lo rapido que el enfoque sigue a lo que hay en el centro, como el motor de una lente "
                         "(1/s: 3 = ~0.4 s, 1 = lento y cinematografico, 10 = casi al instante)"},
                        s.dof_focus_speed, FloatRange{0.2f, 20.0f, 0.05f, "%.2f"});
            }
            if (all || !s.dof_auto_focus) {
                v.field({"dof_focus_distance", "Distancia de enfoque"}, s.dof_focus_distance,
                        FloatRange{0.1f, 1000.0f, 0.05f, "%.2f m"});
            }
            v.field({"dof_aperture", "Apertura (f)", "Numero f: 1.4 desenfoca mucho, 16 casi nada"}, s.dof_aperture,
                    FloatRange{1.0f, 32.0f, 0.1f, "f/%.1f"});
            v.field({"dof_focal_length", "Focal", "Milimetros del objetivo: mas focal, mas desenfoque"},
                    s.dof_focal_length, FloatRange{10.0f, 300.0f, 1.0f, "%.0f mm"});
        }
        v.endGroup();
    }

    if (realistic && v.beginGroup("Rayos de luz")) {
        override_field(kPostLightShafts, "override_light_shafts");
        v.field({"light_shafts", "Activados"}, s.light_shafts);
        if (all || s.light_shafts) {
            v.field({"light_shaft_intensity", "Intensidad"}, s.light_shaft_intensity,
                    FloatRange{0.0f, 4.0f, 0.01f, "%.2f", true});
        }
        v.endGroup();
    }

    if (realistic && v.beginGroup("Antialiasing")) {
        override_field(kPostAntialiasing, "override_antialiasing");
        v.field({"fxaa", "FXAA"}, s.fxaa);
        v.field({"sharpen", "Nitidez", "Enfoque adaptativo al contraste (tipo AMD CAS) tras el antialiasing; 0 = nada"},
                s.sharpen, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.endGroup();
    }

    if (realistic && v.beginGroup("Efectos")) {
        override_field(kPostEffects, "override_effects");
        v.field({"ambient_occlusion", "Oclusion ambiental (SSAO)"}, s.ambient_occlusion);
        v.field({"global_illumination", "Luz rebotada (GI)"}, s.global_illumination);
        v.field({"reflections", "Reflejos"}, s.reflections);
        v.field({"contact_shadows", "Sombras de contacto",
                 "Sombras pequenas del sol (pies en el suelo, piedras, huecos) que las cascadas no ven"},
                s.contact_shadows);
        if (all || s.contact_shadows) {
            v.field({"contact_shadow_length", "Largo maximo (m)",
                     "Tope del rayo. El largo real es el que las cascadas no resuelven (unos centimetros cerca, "
                     "mas lejos): el resto de la sombra ya lo dan las cascadas"},
                    s.contact_shadow_length,
                    FloatRange{0.05f, 3.0f, 0.01f, "%.2f m", true});
            v.field({"contact_shadow_distance", "Distancia (m)",
                     "Hasta donde se ven: se funden suave en el ultimo tercio (sin corte) y nunca pasan de donde "
                     "acaban las sombras en cascada"},
                    s.contact_shadow_distance,
                    FloatRange{5.0f, 200.0f, 1.0f, "%.0f m", true});
        }
        v.field({"volumetric_light", "Luz volumetrica"}, s.volumetric_light);
        if (all || s.volumetric_light) {
            v.field({"volumetric_density", "Densidad del polvo",
                     "Cuanto polvo hay en el aire (en el tramo de abajo). Lo ilumina el sol, las luces y "
                     "tambien el cielo, asi que se ve en todas direcciones. 0.004 = dia claro (rayos de sol entre "
                     "los arboles); 0.015 = bruma; 0.04 = niebla densa"},
                    s.volumetric_density,
                    FloatRange{0.0f, 0.2f, 0.001f, "%.3f /m", true});
            v.field({"volumetric_anisotropy", "Anisotropia", "0 = igual en todas direcciones, "
                                                             "cerca de 1 = hacia delante"},
                    s.volumetric_anisotropy, FloatRange{-0.9f, 0.95f, 0.01f, "%.2f", true});
            v.field({"volumetric_min_distance", "Polvo: desde (m)",
                     "Distancia a la camara donde empieza el polvo: antes el aire queda limpio. El borde se "
                     "funde suave"},
                    s.volumetric_min_distance, FloatRange{0.0f, 450.0f, 0.5f, "%.1f m"});
            v.field({"volumetric_max_distance", "Polvo: hasta (m)",
                     "Hasta donde llega el polvo (y los rayos de luz en el aire). Mas lejos = rayos mas largos, "
                     "pero con los mismos pasos por rayo, mas gruesos. 60 m por defecto"},
                    s.volumetric_max_distance, FloatRange{1.0f, 500.0f, 1.0f, "%.0f m"});
            if (s.volumetric_max_distance < s.volumetric_min_distance + 1.0f) {
                s.volumetric_max_distance = std::min(s.volumetric_min_distance + 1.0f, 500.0f);
            }
        }
        v.field({"fog_density", "Niebla", "Densidad de la niebla a la altura de su base (1/m). 0.0002 = mundo abierto (se "
                                          "ve a kilometros); 0.0018 = bruma; 0.02 = niebla espesa (se ve a unos 150 m); "
                                          "0 = sin niebla. Con la luz volumetrica encendida la iluminan el sol y las "
                                          "lamparas, con sus sombras y sus rayos"},
                s.fog_density, FloatRange{0.0f, 0.05f, 0.0001f, "%.4f /m"});
        v.field({"fog_base_height", "Niebla: altura de la base (m)",
                 "Altura del mundo a la que tiene esa densidad: pon la del fondo del valle o la del agua. Por debajo se "
                 "espesa (hondonadas) y por encima se aclara"},
                s.fog_base_height, FloatRange{-2000.0f, 5000.0f, 0.5f, "%.1f m"});
        v.field({"fog_height_falloff", "Niebla: caida con la altura",
                 "Lo rapido que se aclara al subir (1/m): 0.02 = sube unos 50 m; 0.1 = unos 10 m, a ras de suelo"},
                s.fog_height_falloff, FloatRange{0.0001f, 1.0f, 0.001f, "%.3f /m"});
        v.field({"fog_min_distance", "Niebla: desde (m)",
                 "La niebla empieza a acumularse a esta distancia de la camara: lo cercano queda nitido y el "
                 "horizonte sigue velado"},
                s.fog_min_distance, FloatRange{0.0f, 5000.0f, 1.0f, "%.0f m"});
        v.field({"fog_max_distance", "Niebla: hasta (m)",
                 "Deja de acumularse mas alla (lo de mas lejos no se vela mas). 0 = sin limite"},
                s.fog_max_distance, FloatRange{0.0f, 20000.0f, 10.0f, "%.0f m"});
        v.field({"fog_color", "Niebla: color", "Color de las gotas: blanco = el del sol y el cielo de cada hora. Un tono "
                                               "suave basta (polvo, humo, pantano)"},
                s.fog_color, Vec3Kind::Color);
        if (all || (s.volumetric_light && s.fog_density > 0.0f)) {
            v.field({"fog_banks", "Niebla: bancos",
                     "Cuanto se rompe en bancos y jirones: 0 = lisa; 0.5 = zonas mas y menos espesas; 1 = bancos sueltos "
                     "con aire limpio en medio. No cambia cuanta niebla hay en total. Necesita la luz volumetrica"},
                    s.fog_banks, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
            v.field({"fog_bank_size", "Niebla: tamano de los bancos (m)",
                     "Lo que mide un banco de lado a lado: 10 = un claro del bosque; 40 = un prado; 200 = un valle"},
                    s.fog_bank_size, FloatRange{2.0f, 1000.0f, 1.0f, "%.0f m"});
            v.field({"fog_wind", "Niebla: viento (m/s)", "Hacia donde la arrastra y lo deprisa que va. 1 o 2 m/s = brisa"},
                    s.fog_wind, Vec3Kind::Position);
            v.field({"fog_anisotropy", "Niebla: hacia donde dispersa",
                     "0 = por igual; 0.7 = gotas de verdad: brilla mirando hacia el sol y las lamparas, y de espaldas "
                     "queda azulada"},
                    s.fog_anisotropy, FloatRange{0.0f, 0.95f, 0.01f, "%.2f", true});
            v.field({"fog_sky", "Niebla: cuanto tapa el cielo",
                     "El horizonte lo tapa siempre. Esto es para el cielo de arriba: 0 = limpio, 1 = lo que tapa de "
                     "verdad (dentro de una niebla espesa no se ve)"},
                    s.fog_sky, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
            v.field({"fog_volume_distance", "Niebla: volumen hasta (m)",
                     "Hasta donde es un volumen con bancos, sombras y rayos. Mas alla sigue la misma niebla, lisa. Mas "
                     "corto = mas detalle cerca; no cambia el coste"},
                    s.fog_volume_distance, FloatRange{50.0f, 600.0f, 5.0f, "%.0f m"});
        }
        v.endGroup();
    }

    // Luz fisica (preset Fotorrealista): todo apagado por defecto.
    if (v.beginGroup("Luz fisica")) {
        override_field(kPostPhysical, "override_physical");
        v.field({"physical_sun", "Sol fisico",
                 "El color y la intensidad del sol salen de la atmosfera (lo que el aire deja llegar al suelo): "
                 "blanco calido a mediodia, dorado al atardecer, rojo al ponerse. El color y la intensidad de la "
                 "Luz direccional no cuentan (su direccion, sus sombras y sus capas si)"},
                s.physical_sun);
        v.field({"physical_sky", "Cielo fisico",
                 "El cielo de la atmosfera (Rayleigh, Mie y las nubes volumetricas del Sky) en vez de la foto HDR "
                 "o el degradado del Sky: cielo, sol y luz ambiente cuadran entre si"},
                s.physical_sky);
        v.field({"aerial_perspective", "Perspectiva aerea",
                 "El aire entre la camara y lo lejano: las montanas se azulan y se aclaran con la distancia (menos "
                 "aire cuanto mas alto). 0 = no, 1 = dia muy limpio (se ve a ~80 km), 2 = dia normal (~40 km), "
                 "4 = calima (~20 km)"},
                s.aerial_perspective, FloatRange{0.0f, 8.0f, 0.05f, "%.2f", true});
        v.field({"exposure_adaptation", "Adaptacion del ojo",
                 "Cuanto compensa la auto-exposicion lo que es mas oscuro que un dia de sol. 1 = todo (la sombra "
                 "y lo nublado quedan tan claros como el sol, como siempre); 0.7 = como el ojo: lo oscuro sigue "
                 "algo mas oscuro"},
                s.exposure_adaptation, FloatRange{0.0f, 1.0f, 0.01f, "%.2f", true});
        v.endGroup();
    }

    if (v.beginGroup("Rendimiento")) {
        override_field(kPostPerformance, "override_performance");
        v.field({"lods", "LODs automaticos",
                 "Los modelos estaticos pesados se dibujan simplificados (tambien en las sombras) "
                 "cuando la diferencia no se ve en pantalla"},
                s.lods);
        if (all || s.lods) {
            v.field({"lod_pixel_error", "Error maximo (px)",
                     "Cuantos pixeles puede desviarse la malla simplificada. Mas alto = mas FPS y menos "
                     "detalle a lo lejos"},
                    s.lod_pixel_error, FloatRange{0.25f, 8.0f, 0.05f, "%.2f px", true});
        }
        v.endGroup();
    }
}

// -----------------------------------------------------------------------------
// Registro
// -----------------------------------------------------------------------------

void registerBuiltinComponents(ComponentRegistry& registry) {
    registry.registerComponent<Transform>("Transform", "Transform", "General",
                                          /*removable=*/false, /*addable=*/false);
    registry.registerComponent<MeshRenderer>("MeshRenderer", "Mesh Renderer", "Renderizado");
    registry.registerComponent<Animator>("Animator", "Animator", "Animacion");
    registry.registerComponent<InverseKinematics>("InverseKinematics", "IK (cinematica inversa)", "Animacion");
    registry.registerComponent<ProceduralAnimation>("ProceduralAnimation", "Animacion procedural", "Animacion");
    registry.registerComponent<Skeleton>("Skeleton", "Esqueleto (huesos)", "Animacion");
    registry.registerComponent<BoneSocket>("BoneSocket", "Bone Socket", "Animacion");
    registry.registerComponent<PhysBones>("PhysBones", "Phys Bones", "Animacion");
    registry.registerComponent<PhysBoneCollider>("PhysBoneCollider", "Phys Bone Collider", "Animacion");
    registry.registerComponent<anim::KeyframeAnimation>("KeyframeAnimation", "Animacion por claves", "Animacion");
    registry.registerComponent<Ragdoll>("Ragdoll", "Ragdoll", "Fisica");
    registry.registerComponent<Light>("Light", "Luz", "Renderizado");
    registry.registerComponent<Camera>("Camera", "Camara", "Renderizado");
    registry.registerComponent<Sky>("Sky", "Cielo", "Entorno");
    registry.registerComponent<Weather>("Weather", "Clima", "Entorno");
    registry.registerComponent<environment::Environment>("Environment", "Ambiente (clima y hora)", "Entorno");
    registry.registerComponent<PostProcessing>("PostProcessing", "Post-procesado", "Renderizado");
    registry.registerComponent<Decal>("Decal", "Decal", "Renderizado");
    registry.registerComponent<Outline>("Outline", "Contorno (Outline)", "Renderizado");
    registry.registerComponent<Profiler>("Profiler", "Profiler", "Depuracion");
}

}  // namespace cramion::ecs
