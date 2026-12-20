#version 450

// Luz volumetrica: los rayos de luz que se ven en el aire cuando atraviesa
// el polvo en suspension ("god rays" de volumen, como la niebla volumetrica
// de Unreal o Frostbite): el sol entrando por una ventana o un agujero, el
// cono de un foco, el halo de una farola o una antorcha.
//
// A media resolucion. Para cada pixel se recorre el rayo camara -> superficie
// en kSteps tramos. En cada punto del aire se suma la luz que le llega de
// cada fuente (sol, luces puntuales y focos), cada una con su sombra: el
// polvo desvia una parte hacia la camara.
//
//   dL = T(t) * sigma_s(p) * sum_luces[ fase(cos) * L_luz(p) * visibilidad(p) ] dt
//   T  = exp(-integral sigma_t)                                   (Beer-Lambert)
//
// Cada tramo se integra de forma analitica (Hillaire, "Physically Based and
// Unified Volumetric Rendering in Frostbite", SIGGRAPH 2015): estable aunque
// los tramos sean largos.
//
// La fase es Henyey-Greenstein (el polvo dispersa sobre todo hacia delante:
// los rayos se ven mucho mas mirando hacia la luz) mezclada con algo de
// isotropa para que tambien se intuyan de espaldas a ella.
//
// Ademas del sol y las luces, el polvo recibe la luz del CIELO desde todas
// direcciones (el "Sky Light" de la niebla volumetrica de Unreal). Sin ella
// el polvo solo existia mirando hacia el sol (la fase HG con g = 0.6 da ~25
// veces mas luz de frente que de espaldas) y de espaldas el aire quedaba
// perfectamente limpio. Es la radiancia media del cielo (termino constante
// de sus armonicos esfericos); a la sombra del sol se atenua (interiores,
// bajo los arboles: ahi el cielo se ve poco).
//
// Las luces locales solo se evaluan en el tramo del rayo que cruza su esfera
// de alcance: una farola al fondo no cuesta nada en los pixeles cuyo rayo no
// pasa cerca.
//
// Sin ruido ni parpadeo: el punto de partida de los tramos sigue un patron
// Bayer 4x4 FIJO, y lighting.frag promedia una ventana 4x4 (con pesos de
// profundidad), como hace con el SSAO. 16 desplazamientos x 32 tramos = 512
// muestras por pixel sin filtro temporal.
//
// Salida: rgb = luz dispersada hacia la camara, a = transmitancia (cuanto de
// la superficie de detras llega).


#extension GL_GOOGLE_include_directive : require

// Las luces, las sombras, el polvo y los volumenes (compartido con
// volumetric_froxels.comp, la niebla de lo transparente).
#include "volumetric_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_volume;

void main() {
    float density = push.params.x;
    bool has_fog_volumes = fog_volumes.count.x > 0;
    if (density <= 0.0 && !has_fog_volumes) {
        out_volume = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Pixel de resolucion completa que representa a este de media (como la
    // GI: lighting.frag hace la misma cuenta al ampliar).
    ivec2 full_size = textureSize(g_depth, 0);
    ivec2 half_pixel = ivec2(gl_FragCoord.xy);
    ivec2 pixel = min(half_pixel * 2, full_size - 1);
    float depth = texelFetch(g_depth, pixel, 0).r;
    vec2 uv = (vec2(pixel) + 0.5) / vec2(full_size);

    // Rayo en el mundo hasta la superficie (o hasta la distancia maxima, en
    // el cielo).
    vec3 view_position = viewFromDepth(uv, min(depth, 0.999999));
    // Perspectiva: desde la camara. Ortografica (P[2][3] = 0): rayos
    // paralelos (-Z de la vista) desde el plano cercano de cada pixel.
    vec3 view_origin = camera.projection[2][3] == 0.0 ? viewFromDepth(uv, 0.0) : vec3(0.0);
    vec3 ray_origin = camera.position.xyz + transpose(mat3(camera.view)) * view_origin;
    vec3 direction = transpose(mat3(camera.view)) * normalize(view_position - view_origin);
    float max_distance = push.params.w;
    float march_distance =
        depth >= 1.0 ? max_distance : min(length(view_position - view_origin), max_distance);

    // --- Sol: la fase es la misma en todo el rayo ---
    vec3 sun_radiance = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
    bool has_sun = dot(sun_radiance, sun_radiance) > 0.0;
    vec3 to_sun = normalize(-lights.sun_direction_intensity.xyz);
    vec3 sun_source = sun_radiance * phaseFunction(dot(direction, to_sun));

    // --- Que tramo del rayo cruza cada luz local (las que no toca, fuera) ---
    bool local_lights = push.quality.y < 0.5;
    int point_count = local_lights ? min(lights.counts.x, kMaxPointLights) : 0;
    int spot_count = local_lights ? min(lights.counts.y, kMaxSpotLights) : 0;
    vec2 point_segments[kMaxPointLights];
    vec2 spot_segments[kMaxSpotLights];
    bool any_local = false;
    for (int i = 0; i < point_count; ++i) {
        point_segments[i] = sphereSegment(ray_origin, direction,
                                          lights.points[i].position_range.xyz,
                                          lights.points[i].position_range.w, march_distance);
        any_local = any_local || point_segments[i].x < point_segments[i].y;
    }
    for (int i = 0; i < spot_count; ++i) {
        spot_segments[i] = sphereSegment(ray_origin, direction,
                                         lights.spots[i].position_range.xyz,
                                         lights.spots[i].position_range.w, march_distance);
        any_local = any_local || spot_segments[i].x < spot_segments[i].y;
    }
    // Luz del cielo dispersada: radiancia media L de todas direcciones por
    // la fase isotropa 1/(4 pi) integrada en la esfera (4 pi) = L.
    vec3 sky_source = max(irradiance_sh.coefficients[0].rgb * 0.282095, vec3(0.0)) * kSkyScatter;
    bool has_sky = dot(sky_source, sky_source) > 0.0;
    if (!has_sun && !any_local && !has_sky) {
        out_volume = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Sin volumenes de niebla el rayo solo recorre el tramo con polvo: todos
    // los pasos caen donde hay algo (con "desde" a 100 m, antes la mitad
    // de los pasos se gastaban en aire limpio).
    float march_start = has_fog_volumes ? 0.0 : min(push.quality.z, march_distance);
    float march_end = has_fog_volumes ? march_distance : min(march_distance, push.quality.w);
    if (march_end <= march_start) {
        out_volume = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    int steps = clamp(int(push.quality.x + 0.5), 8, kSteps);
    float dt = (march_end - march_start) / float(steps);
    float jitter = bayer4(half_pixel);

    if (has_sun) sunRayStart(ray_origin, direction);

    vec3 scattered = vec3(0.0);
    float transmittance = 1.0;
    for (int i = 0; i < kSteps; ++i) {
        if (i >= steps) {
            break;
        }
        float t = march_start + (float(i) + jitter) * dt;
        vec3 p = ray_origin + direction * t;

        // Polvo sin color (dispersa todas las longitudes de onda igual) y sin
        // absorcion: extincion = dispersion.
        float window = density > 0.0 ? dustWindow(t) : 0.0;
        float sigma_dust = window > 0.0 ? density * window * dust(p, push.params.z) : 0.0;
        vec3 fog_albedo_sigma = vec3(0.0);
        float sigma_fog = has_fog_volumes ? fogVolumeDensity(p, push.params.z, fog_albedo_sigma) : 0.0;
        float sigma = sigma_dust + sigma_fog;
        if (sigma <= 1e-7) {
            continue;
        }
        float step_transmittance = exp(-sigma * dt);

        // Luz que llega a este punto del aire, ya por su fase hacia la camara.
        float sun_visible = has_sun ? sunVisibility(t) : 1.0;
        vec3 incoming = has_sun ? sun_source * sun_visible : vec3(0.0);
        incoming += sky_source * mix(0.35, 1.0, sun_visible);

        // Luces locales: cada una en su trozo del paso [t0, t1] (lo que cae
        // dentro de su esfera de alcance), con sus propias submuestras. Es
        // una integral en metros: no se vuelve a multiplicar por el paso.
        vec3 local_integral = vec3(0.0);
        if (any_local) {
            float t0 = march_start + float(i) * dt;
            float t1 = t0 + dt;
            for (int l = 0; l < point_count; ++l) {
                float a = max(t0, point_segments[l].x);
                float b = min(t1, point_segments[l].y);
                if (b <= a) continue;
                int n = clamp(int(ceil((b - a) / kLocalSampleSpacing)), 1, kLocalSamples);
                float h = (b - a) / float(n);
                for (int k = 0; k < n; ++k) {
                    local_integral += pointIncoming(l, ray_origin + direction * (a + (float(k) + jitter) * h),
                                                    direction) * h;
                }
            }
            for (int l = 0; l < spot_count; ++l) {
                float a = max(t0, spot_segments[l].x);
                float b = min(t1, spot_segments[l].y);
                if (b <= a) continue;
                int n = clamp(int(ceil((b - a) / kLocalSampleSpacing)), 1, kLocalSamples);
                float h = (b - a) / float(n);
                for (int k = 0; k < n; ++k) {
                    local_integral += spotIncoming(l, ray_origin + direction * (a + (float(k) + jitter) * h),
                                                   direction) * h;
                }
            }
        }

        // Integral exacta del tramo con la fuente constante (el polvo sin
        // color, los volumenes con el suyo). La de las locales ya viene en
        // metros: se le aplica la misma transmitancia media del tramo.
        vec3 scatter = vec3(sigma_dust) + fog_albedo_sigma;
        float in_step = (1.0 - step_transmittance) / max(sigma, 1e-6);  // integral de e^(-sigma s), en metros
        scattered += transmittance * (incoming * scatter * in_step + scatter * local_integral * (in_step / dt));
        transmittance *= step_transmittance;
    }

    out_volume = vec4(scattered, transmittance);
}
