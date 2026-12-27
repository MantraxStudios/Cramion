// Path tracing: todo menos el punto de entrada. Lo usan path_trace.comp
// (ray queries, cualquier GPU con rayos) y path_trace.rgen (pipeline de rayos
// con Shader Execution Reordering). Antes de incluirlo: rt_common.glsl.

// El rayo de cada rebote: cada punto de entrada lo lanza a su manera.
bool traceBounce(vec3 origin, vec3 direction, float max_distance, out RtHit hit);

layout(set = 0, binding = 7) uniform sampler2D g_albedo;    // rgb = albedo (sRGB), a = oclusion del material
layout(set = 0, binding = 8) uniform sampler2D g_material;  // rgb = emision, a = metalicidad
layout(set = 0, binding = 9, rgba32f) uniform image2D accumulation;
// Modelo de sombreado de Disney del G-buffer (el primer punto de cada camino).
layout(set = 0, binding = 10) uniform sampler2D g_shading;
// Luz del sol que dejan pasar las nubes, vista desde el, y las nubes que quedan
// delante de lo que se ve (como lighting_body.glsl).
layout(set = 0, binding = 13) uniform sampler2DArray cloud_shadow_map;
layout(set = 0, binding = 14) uniform sampler2DArray clouds_map;
#include "cloud_layer.glsl"

// Volumen del aire (AirVolume.h): la niebla con bancos, sombras y rayos.
layout(set = 0, binding = 15) uniform sampler3D volumetric_map;

#include "air_volume.glsl"
#include "disney_brdf.glsl"

// push.params: x = numero de camino (semilla), y = caminos ya sumados (0 =
// empezar de nuevo; -1 = EN TIEMPO REAL, ver abajo), z = rebotes maximos,
// w = 1 si este frame suma un camino (0 = ya llego al tope: solo se muestra
// la media). push.previous_view_projection no se usa aqui como matriz:
//   columna 0: x = radio angular del sol (radianes)
//   columna 1: volumen del aire: x = alcance (m), y = rebanadas, z = 1 si lleva
//              la niebla por altura, w = 1 si esta vista lo lleva
//   columna 2: rgb = color de la niebla (lineal), w = altura de su base (m)
//   columna 3: x = desde donde se acumula (m), y = hasta donde
//
// En tiempo real (VulkanRenderer::pathTracingRealtimeActive) no se acumula:
// cada frame escribe la radiancia de UN camino, sin niebla, en la imagen que
// lee lighting_body.glsl (tracedLight): alli se le pone el aire, y DLSS Ray
// Reconstruction limpia el ruido al escalar. a = 1 si el camino vio el cielo.

float sunAngularRadius() {
    return clamp(push.previous_view_projection[0].x, 0.0005, 0.2);  // el sol real: 0.00465 (0.53 grados)
}
const float kFireflyClamp = 12.0;         // tope de la luz indirecta por camino
const float kMaxDistance = 1000.0;

// --- Numeros aleatorios: PCG por pixel y camino ---
uint rng_state;

uint pcgNext() {
    rng_state = rng_state * 747796405u + 2891336453u;
    uint word = ((rng_state >> ((rng_state >> 28u) + 4u)) ^ rng_state) * 277803737u;
    return (word >> 22u) ^ word;
}

float random01() {
    return float(pcgNext()) * (1.0 / 4294967296.0);
}

// --- Material en un punto ---
struct Surface {
    vec3 position;
    vec3 normal;
    // La cara real (sin normal map): para separar el origen de los rayos y
    // que los rebotes no entren en la propia superficie (ver
    // gbufferGeometricNormal en rt_common.glsl).
    vec3 geometric;
    vec3 albedo;
    vec3 emission;
    float metallic;
    float roughness;
    float reflectance;  // F0 de la parte no metalica
    // Sol que deja pasar el propio relieve del material (parallax, hierba): el
    // del G-buffer en el primer punto; en los rebotes, todo.
    float sun_light;
    // Modelo de Disney: el del G-buffer en el primer punto; en los rebotes,
    // el estandar (las tablas de materiales de los rayos no lo llevan).
    ShadingModel model;
};

void basis(vec3 n, out vec3 t, out vec3 b) {
    vec3 helper = abs(n.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    t = normalize(cross(helper, n));
    b = cross(n, t);
}

vec3 fresnelSchlick(float cosine, vec3 f0) {
    return f0 + (1.0 - f0) * pow(1.0 - clamp(cosine, 0.0, 1.0), 5.0);
}

float ggxD(float n_dot_h, float alpha) {
    float a2 = alpha * alpha;
    float d = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
    return a2 / (kPi * d * d);
}

float smithG1(float n_dot_x, float alpha) {
    float a2 = alpha * alpha;
    return 2.0 * n_dot_x / (n_dot_x + sqrt(a2 + (1.0 - a2) * n_dot_x * n_dot_x));
}

// Energia que devuelve lo rugoso. El GGX de un solo rebote pierde la luz que
// rebota varias veces entre microfacetas: un hierro muy rugoso se quedaba en
// el 60 % de lo que refleja. Se le devuelve tenida de su color, como el
// "Multiscatter GGX" de Cycles y como la iluminacion normal
// (energyCompensation en lighting_body.glsl, que la saca de una tabla). Aqui,
// con el ajuste de MaterialX del albedo direccional
// (mx_ggx_dir_albedo_analytic; error medio 0.008 frente al calculo exacto). En
// lo pulido no falta nada y el ajuste falla de canto: ahi se apaga.
vec3 multiscatterEnergy(vec3 f0, float roughness, float n_dot_v) {
    float x = clamp(n_dot_v, 0.0, 1.0);
    float y = roughness * roughness;
    vec4 r = vec4(0.1003, 0.9345, 1.0, 1.0) + vec4(-0.6303, -2.323, -1.765, 0.2281) * x +
             vec4(9.748, 2.229, 8.263, 15.94) * y + vec4(-2.038, -3.748, 11.53, -55.83) * (x * y) +
             vec4(29.34, 1.424, 28.96, 13.08) * (x * x) + vec4(-8.245, -0.7684, -7.507, 41.26) * (y * y) +
             vec4(-26.44, 1.436, -36.11, 54.9) * (x * x * y) + vec4(19.99, 0.2913, 15.86, 300.2) * (x * y * y) +
             vec4(-5.448, 0.6286, 33.37, -285.1) * (x * x * y * y);
    vec2 ab = clamp(r.xy / r.zw, 0.0, 1.0);
    float reflected = clamp(ab.x + ab.y, 0.25, 1.0);
    return 1.0 + f0 * ((1.0 / reflected - 1.0) * smoothstep(0.1, 0.35, roughness));
}

// BRDF x coseno hacia `l`, para la luz directa: el mismo modelo de Disney
// que lighting.frag (alli con pi dentro de las luces, aqui sin el).
vec3 evalBrdf(Surface s, vec3 v, vec3 l) {
    vec3 f0 = disneyF0(s.model, s.albedo, s.reflectance, s.metallic);
    vec3 energy = multiscatterEnergy(f0, s.roughness, dot(s.normal, v));
    vec3 result = disneyBrdf(s.model, s.normal, v, l, s.albedo, s.roughness, s.metallic, f0, energy, 0.0);
    // Lo que atraviesa una hoja se suma a lo que refleja, desde el mismo angulo
    // que en lighting_body.glsl (la hierba envuelve mas). Antes solo contaba con
    // la luz del todo por detras: un prado a contraluz, con las normales casi
    // de suelo, se quedaba gris.
    if (dot(s.normal, l) < (s.model.model == kShadingGrass ? 0.35 : 0.2)) {
        result += disneyTranslucency(s.model, s.normal, v, l, s.albedo, s.metallic);
    }
    return result / kPi;
}

// Normal visible de GGX (Heitz 2018) en el espacio tangente (z = normal).
vec3 sampleGgxVndf(vec3 v_local, float alpha, vec2 xi) {
    vec3 vh = normalize(vec3(alpha * v_local.x, alpha * v_local.y, v_local.z));
    float len2 = vh.x * vh.x + vh.y * vh.y;
    vec3 t1 = len2 > 0.0 ? vec3(-vh.y, vh.x, 0.0) * inversesqrt(len2) : vec3(1.0, 0.0, 0.0);
    vec3 t2 = cross(vh, t1);
    float r = sqrt(xi.x);
    float phi = 2.0 * kPi * xi.y;
    float p1 = r * cos(phi);
    float p2 = r * sin(phi);
    float s = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - s) * sqrt(1.0 - p1 * p1) + s * p2;
    vec3 nh = p1 * t1 + p2 * t2 + sqrt(max(0.0, 1.0 - p1 * p1 - p2 * p2)) * vh;
    return normalize(vec3(alpha * nh.x, alpha * nh.y, max(0.0, nh.z)));
}

// Por donde sigue un camino al rebotar.
const int kLobeDiffuse = 0;
const int kLobeSpecular = 1;
const int kLobeThrough = 2;  // atraviesa la hoja y sale por la cara de atras

// Una hoja o una brizna: la luz de detras la atraviesa. (La piel y la cera
// tambien dejan pasar luz, pero son gruesas: un rayo no sale por detras.)
bool thinLeaf(ShadingModel model) {
    return shadingTranslucency(model) > 0.0 && shadingThickness(model) < 0.2;
}

// Elige la direccion del siguiente rebote y devuelve el peso (BRDF x coseno /
// probabilidad) y lo apretado del reparto (`pdf`: muy alta en un espejo, 0.3
// en lo difuso). false si el camino se acaba.
bool sampleBrdf(Surface s, vec3 v, out vec3 direction, out vec3 weight, out float pdf, out int lobe) {
    pdf = 0.0;
    lobe = kLobeDiffuse;
    vec3 n = s.normal;
    vec3 t;
    vec3 b;
    basis(n, t, b);
    float n_dot_v = max(dot(n, v), 1e-4);
    vec3 f0 = mix(vec3(s.reflectance), s.albedo, s.metallic);
    // Probabilidad de ir por el especular: lo que refleja de frente.
    float p_specular = clamp(mix(luminance(fresnelSchlick(n_dot_v, f0)), 1.0, s.metallic), 0.1, 0.9);
    // Hojas y briznas: la luz del cielo y la rebotada que les llega por detras
    // las atraviesa y sale tenida por este lado (la misma cuenta que el
    // ambiente de lighting_body.glsl). Sin ella, una mata a la sombra se
    // quedaba en poco mas que el brillo gris del cielo.
    vec3 transmitted = thinLeaf(s.model) ? translucencyColor(s.model, s.albedo) *
                                               (shadingTranslucency(s.model) * 0.5 * (1.0 - s.metallic))
                                         : vec3(0.0);
    float transmitted_light = luminance(transmitted);
    float p_through = (1.0 - p_specular) * transmitted_light /
                      max(transmitted_light + luminance(s.albedo), 1e-4);
    vec2 xi = vec2(random01(), random01());
    float pick = random01();

    if (pick < p_specular) {
        lobe = kLobeSpecular;
        float alpha = max(s.roughness * s.roughness, 0.002);
        vec3 v_local = vec3(dot(v, t), dot(v, b), n_dot_v);
        vec3 h_local = sampleGgxVndf(v_local, alpha, xi);
        vec3 h = t * h_local.x + b * h_local.y + n * h_local.z;
        direction = reflect(-v, h);
        float n_dot_l = dot(n, direction);
        if (n_dot_l <= 0.0) {
            return false;
        }
        // Con VNDF el peso se queda en F * G2 / G1(v), con la G2 de Smith
        // correlacionada (la de Cycles y la iluminacion normal; la separable
        // oscurecia de canto).
        vec3 f = fresnelSchlick(max(dot(v, h), 0.0), f0);
        float g1_v = smithG1(n_dot_v, alpha);
        float g1_l = smithG1(n_dot_l, alpha);
        float g2_over_g1 = (1.0 / g1_v) / max(1.0 / g1_v + 1.0 / max(g1_l, 1e-6) - 1.0, 1e-6);
        weight = f * multiscatterEnergy(f0, s.roughness, n_dot_v) * g2_over_g1 / p_specular;
        pdf = ggxD(clamp(dot(n, h), 0.0, 1.0), alpha) * g1_v / (4.0 * n_dot_v);
        return true;
    }

    // Difuso: coseno (el coseno y el 1/pi se van con la probabilidad).
    float phi = 2.0 * kPi * xi.y;
    float sin_theta = sqrt(xi.x);
    if (pick < p_specular + p_through) {
        lobe = kLobeThrough;
        direction = normalize(t * (sin_theta * cos(phi)) + b * (sin_theta * sin(phi)) - n * sqrt(1.0 - xi.x));
        weight = transmitted / p_through;
        pdf = max(-dot(n, direction), 0.0) / kPi;
        return true;
    }
    direction = normalize(t * (sin_theta * cos(phi)) + b * (sin_theta * sin(phi)) + n * sqrt(1.0 - xi.x));
    vec3 f = fresnelSchlick(max(dot(n, direction), 0.0), f0);
    weight = (1.0 - f) * s.albedo * (1.0 - s.metallic) / max(1.0 - p_specular - p_through, 1e-4);
    pdf = max(dot(n, direction), 0.0) / kPi;
    return true;
}

// Visibilidad de un rayo de sombra con la fuerza de sombra de la luz
// (1 = sombra completa: tapado no llega nada).
float shadowVisibility(vec3 origin, vec3 direction, float distance, float strength) {
    if (strength <= 0.0) {
        return 1.0;
    }
    return unoccluded(origin, direction, distance) ? 1.0 : 1.0 - strength;
}

// Luz del sol que dejan pasar las nubes en un punto (lighting_body.glsl).
float cloudShadow(vec3 world_position, vec3 to_sun) {
    return cloudSunlight(cloud_shadow_map, lights.cloud_shadow, world_position, to_sun);
}

// Un punto al azar dentro de una esfera de radio 1 (el tamano de una bombilla).
vec3 randomInSphere() {
    float z = random01() * 2.0 - 1.0;
    float phi = 2.0 * kPi * random01();
    float r = sqrt(max(0.0, 1.0 - z * z));
    return vec3(r * cos(phi), r * sin(phi), z) * pow(random01(), 1.0 / 3.0);
}

// Luz directa en un punto: el sol y una luz local.
//
// La intensidad de las luces del motor va "por pi" (lighting.frag: difuso =
// albedo x luz x N.L, sin el 1/pi): se multiplica por pi para que el path
// tracing vea lo mismo que el raster. El cielo si es radiancia fisica.
vec3 directLight(Surface s, vec3 v) {
    vec3 result = vec3(0.0);
    vec3 origin = s.position + s.geometric * (0.01 + (0.0005 + lights.rain.w * 1.5) * length(s.position - camera.position.xyz));

    // --- Sol: una direccion dentro de su disco ---
    vec3 to_sun = -normalize(lights.sun_direction_intensity.xyz);
    float sun_radius = sunAngularRadius();
    float sun_light = s.sun_light * cloudShadow(s.position, to_sun);
    // Las plantas y la hierba alta no estan en la escena de rayos: su mapa.
    sun_light *= plantShadow(s.position, s.model.model == kShadingGrass ? 1.0 : 0.0, random01(), 3);
    // (Lo que deja pasar la luz la recibe tambien del todo por detras: con el
    // mismo corte que lo opaco, las hojas a contraluz se quedaban sin sol.)
    if (lights.sun_direction_intensity.w > 0.0 && sun_light > 0.0 &&
        (shadingTranslucency(s.model) > 0.0 || dot(s.normal, to_sun) > -max(sun_radius, 0.35))) {
        vec3 t;
        vec3 b;
        basis(to_sun, t, b);
        float r = sun_radius * sqrt(random01());
        float phi = 2.0 * kPi * random01();
        vec3 l = normalize(to_sun + t * (r * cos(phi)) + b * (r * sin(phi)));
        vec3 brdf = evalBrdf(s, v, l);
        if (max(brdf.r, max(brdf.g, brdf.b)) > 0.0) {
            vec3 sun = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w * kPi;
            // Una hoja no se tapa a si misma: su copia en la escena de rayos esta
            // quieta y no donde la lleva el viento (como en rt_shadows.comp).
            vec3 sun_origin = origin;
            if (s.model.model == kShadingGrass ||
                (s.model.model == kShadingSubsurface && shadingThickness(s.model) < 0.2)) {
                sun_origin = s.position + l * ((s.model.model == kShadingGrass ? 0.12 : 0.25) +
                                               0.002 * length(s.position - camera.position.xyz));
            }
            result += brdf * sun * sun_light * shadowVisibility(sun_origin, l, 10000.0, lights.ambient_color.w);
        }
    }

    // --- Una luz local (puntual o foco) ---
    // Elegida segun lo que aporta cada una sin mirar su sombra (muestreo por
    // reservorio) y dividida por su probabilidad: la media de muchos caminos
    // es la suma de todas. Antes se elegia a ciegas: con diez antorchas, nueve
    // de cada diez caminos caian en una que alli no llega y el ruido era el
    // mayor de la imagen.
    int points = min(lights.counts.x, kMaxPointLights);
    int spots = min(lights.counts.y, kMaxSpotLights);
    int total = points + spots;
    if (total > 0) {
        bool envelops = shadingTranslucency(s.model) > 0.0 || s.model.model == kShadingHair ||
                        s.model.model == kShadingGrass;
        float pick = random01();
        float weight_sum = 0.0;
        float chosen_weight = 0.0;
        vec3 chosen_position = vec3(0.0);
        vec3 chosen_radiance = vec3(0.0);
        float chosen_strength = 0.0;
        float chosen_bulb = 0.0;
        for (int i = 0; i < total; ++i) {
            bool spot = i >= points;
            int k = spot ? i - points : i;
            vec4 position_range = spot ? lights.spots[k].position_range : lights.points[k].position_range;
            vec3 to_light = position_range.xyz - s.position;
            float d = length(to_light);
            if (d >= position_range.w) continue;
            vec3 l = to_light / max(d, 0.0001);
            float facing = dot(s.normal, l);
            facing = envelops ? 0.3 + 0.7 * abs(facing) : facing;
            if (facing <= 0.0) continue;
            vec3 radiance;
            float strength;
            float bulb;
            if (spot) {
                float cosine = dot(-l, normalize(lights.spots[k].direction_intensity.xyz));
                float inner_cos = lights.spots[k].color_inner.a;
                float outer_cos = lights.spots[k].outer_shadow.x;
                float cone = clamp((cosine - outer_cos) / max(inner_cos - outer_cos, 0.0001), 0.0, 1.0);
                radiance = lights.spots[k].color_inner.rgb * lights.spots[k].direction_intensity.w * cone * cone;
                strength = lights.spots[k].outer_shadow.z;
                bulb = lights.spots[k].outer_shadow.w;
            } else {
                radiance = lights.points[k].color_intensity.rgb * lights.points[k].color_intensity.a;
                strength = lights.points[k].shadow.y;  // 0 si la luz no proyecta
                bulb = lights.points[k].shadow.z;
            }
            radiance *= attenuation(d, position_range.w);
            float weight = luminance(radiance) * facing;
            if (weight <= 0.0) continue;
            weight_sum += weight;
            float p = weight / weight_sum;
            if (pick < p) {
                chosen_weight = weight;
                chosen_position = position_range.xyz;
                chosen_radiance = radiance;
                chosen_strength = strength;
                chosen_bulb = bulb;
                pick /= p;
            } else {
                pick = (pick - p) / max(1.0 - p, 1e-6);
            }
        }
        if (chosen_weight > 0.0) {
            // La bombilla tiene tamano: la sombra se abre con la distancia.
            vec3 target = chosen_position + randomInSphere() * chosen_bulb;
            vec3 to_light = target - s.position;
            float d = length(to_light);
            vec3 l = to_light / max(d, 0.0001);
            vec3 brdf = evalBrdf(s, v, l);
            if (max(brdf.r, max(brdf.g, brdf.b)) > 0.0) {
                vec3 to_target = target - origin;
                float reach = length(to_target);
                float visibility = shadowVisibility(origin, to_target / max(reach, 0.0001),
                                                    max(reach - max(0.05, chosen_bulb), 0.0), chosen_strength);
                result += brdf * chosen_radiance * kPi * visibility * (weight_sum / chosen_weight);
            }
        }
    }
    return result;
}

// Material de un punto de impacto de un rayo (sin normal map).
Surface hitSurface(RtHit hit, float lod) {
    Surface s;
    // Un bloque (voxel_occupancy.glsl): su color de la ocupacion, rugoso.
    if (isVoxelHit(hit)) {
        s.position = hit.position;
        s.normal = hit.normal;
        s.geometric = hit.normal;
        s.albedo = voxelAlbedo(hit.material & 255u);
        s.metallic = 0.0;
        s.roughness = 0.9;
        s.reflectance = 0.04;
        s.sun_light = 1.0;
        s.model = standardShading();
        s.emission = vec3(0.0);
        return s;
    }
    RtMaterial material = rt_materials[hit.material];
    s.position = hit.position;
    s.normal = hit.normal;
    s.geometric = hit.normal;
    vec3 drawn = textureLod(rt_textures[nonuniformEXT(material.albedo_texture)], hit.uv,
                            textureLevel(material.albedo_texture, hit, lod)).rgb;
    groundPhoto(hit, material, drawn, s.normal);
    s.albedo = toLinear(drawn) * material.base_color.rgb;
    vec4 mr = textureLod(rt_textures[nonuniformEXT(material.metallic_roughness_texture)], hit.uv,
                         textureLevel(material.metallic_roughness_texture, hit, lod));
    s.metallic = clamp(material.params.x * mr.b, 0.0, 1.0);
    s.roughness = clamp(material.params.y * mr.g, 0.04, 1.0);
    s.reflectance = 0.04;
    s.sun_light = 1.0;
    s.model = standardShading();
    s.emission = vec3(0.0);
    if (any(greaterThan(material.emissive.rgb, vec3(0.0)))) {  // sin emision, la textura no importa
        s.emission = toLinear(textureLod(rt_textures[nonuniformEXT(material.emissive_texture)], hit.uv,
                                         textureLevel(material.emissive_texture, hit, lod)).rgb) *
                     material.emissive.rgb * kEmissiveIntensity;
    }
    return s;
}

// Niebla por altura (la formula de heightFog, lighting.frag) entre la camara y
// un punto: cuanta tapa (0..1). `from` = desde que distancia cuenta (m).
const float kFogHeightFalloff = 0.08;

float fogAmount(vec3 ray_direction, float distance_to_point, float from) {
    if (lights.clouds.y <= 0.0) return 0.0;
    float falloff = lights.clouds.z > 0.0 ? lights.clouds.z : kFogHeightFalloff;
    float until = min(distance_to_point, push.previous_view_projection[3].y);
    float span = until - from;
    if (span <= 0.0) return 0.0;
    // Forma estable (exponentes acotados): antes exp() se desbordaba y salia NaN.
    float b = falloff * ray_direction.y;
    float a0 = -(camera.position.y + ray_direction.y * from - push.previous_view_projection[2].w) * falloff;
    float a1 = a0 - b * span;
    float a_max = max(a0, a1);
    float optical = abs(b) > 0.0001
        ? lights.clouds.y * exp(min(a_max, 80.0)) * (1.0 - exp(min(a0, a1) - a_max)) / abs(b)
        : lights.clouds.y * exp(min(a0, 80.0)) * span;
    return clamp(1.0 - exp(-max(optical, 0.0)), 0.0, 1.0);
}

// El path tracing sustituye a la iluminacion, asi que la niebla la pone el.
// `sky_visibility`: si el primer rebote de este camino vio el cielo (la media
// de muchos caminos es la visibilidad del cielo que la iluminacion saca de la
// GI).
vec3 applyFog(vec3 color, vec3 position, float sky_visibility) {
    vec3 to_point = position - camera.position.xyz;
    float distance_to_point = length(to_point);
    vec3 ray_direction = to_point / max(distance_to_point, 1e-4);
    float fog = fogAmount(ray_direction, distance_to_point, push.previous_view_projection[3].x);

    // Los coeficientes ya vienen divididos por pi (ibl_sh.comp): como en
    // lighting.frag, sin dividir otra vez (la niebla salia ~3 veces mas oscura).
    vec3 fog_color = max(irradiance_sh.coefficients[0].rgb * 0.282095, vec3(0.0));
    float sun_alignment = max(dot(ray_direction, lights.sky_sun.xyz), 0.0);
    fog_color += toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w *
                 pow(sun_alignment, 10.0) * 0.35 * smoothstep(-0.05, 0.1, lights.sky_sun.y);
    fog_color *= mix(0.08, 1.0, sky_visibility);
    fog_color += toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * 0.05;
    return mix(color, fog_color * push.previous_view_projection[2].rgb, fog);
}

// La imagen a traves del volumen del aire: se pone sobre la media de los
// caminos (no dentro de ella), asi los bancos se mueven con el viento sin
// empezar la imagen de nuevo.
vec3 throughAir(vec3 color, vec3 position, vec2 uv) {
    vec4 grid = push.previous_view_projection[1];
    vec3 to_point = position - camera.position.xyz;
    float distance_to_point = length(to_point);
    vec3 ray_direction = to_point / max(distance_to_point, 1e-4);
    if (grid.z > 0.5 && distance_to_point > grid.x) {
        float fog = fogAmount(ray_direction, distance_to_point, max(push.previous_view_projection[3].x, grid.x));
        color = mix(color, airFar(volumetric_map, uv), fog);
    }
    vec4 volume = airUntil(volumetric_map, uv, distance_to_point, grid.x, grid.y);
    return color * volume.a + volume.rgb;
}

// El cielo que ve un rayo que se escapa, con sus nubes (cloud_dome.comp): son las
// que iluminan un dia nublado. `pdf` = la del rebote menos apretado del camino:
// cuanto mas ancho, mas borrosas (sin ruido). El disco del sol no va aqui: su luz,
// con su sombra de nubes, la pone directLight().
vec3 skyRadiance(vec3 position, vec3 direction, float pdf) {
    vec3 sky = textureLod(environment_map, direction, 0.0).rgb;
    if (lights.clouds.x > 0.5 && direction.y > 0.0) {
        float wide = min(3.2 / sqrt(max(pdf, 1e-4)), 1.0);
        vec4 seen = cloudDome(cloud_shadow_map, position, direction, wide);
        // Lo difuso, con lo mismo que se sube la luz ambiente bajo un cielo cerrado
        // (cloud_light.comp); lo pulido refleja lo que se ve.
        vec3 clouded = (sky * seen.a + seen.rgb) * mix(1.0, max(irradiance_sh.coefficients[0].w, 1.0), wide);
        // (Justo en el horizonte empieza el suelo del cubo: sin escalon.)
        sky = mix(sky, clouded, smoothstep(0.0, 0.02, direction.y));
    }
    return sky;
}

// Desde donde se busca lo que se ve en la escena de rayos (m), y cuanto puede
// distar (parte de la distancia a la camara).
const float kFarStart = 80.0;
const float kFarSlack = 0.03;

void pathTracePixel(ivec2 pixel, ivec2 size) {
    bool realtime = push.params.y < -0.5;
    float depth = texelFetch(g_depth, pixel, 0).r;
    if (depth >= 1.0) {
        // Cielo: lo pinta la iluminacion (en tiempo real, despues de esto).
        if (realtime) imageStore(output_image, pixel, vec4(0.0, 0.0, 0.0, 1.0));
        return;
    }

    vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
    vec3 position = worldFromDepth(uv, depth);

    vec4 accumulated = push.params.y > 0.5 ? imageLoad(accumulation, pixel) : vec4(0.0);

    if (push.params.w > 0.5) {
        // Semilla con un hash de cada entrada: con una suma lineal, pixeles y
        // frames distintos (1973 dx + 9277 dy + 26699 df = 0) repetian la
        // misma secuencia y el ruido formaba una reticula.
        rng_state = cacheHash(uint(pixel.x) ^ cacheHash(uint(pixel.y) ^ cacheHash(uint(push.params.x))));
        pcgNext();

        // --- Primer punto: el G-buffer ---
        vec4 normal_sample = texelFetch(g_normal, pixel, 0);
        vec4 material_sample = texelFetch(g_material, pixel, 0);
        Surface s;
        s.position = position;
        s.normal = decodeNormal(normal_sample.rg);
        s.roughness = clamp(normal_sample.b, 0.04, 1.0);
        s.reflectance = normal_sample.a;
        vec4 albedo_sample = texelFetch(g_albedo, pixel, 0);
        s.albedo = toLinear(albedo_sample.rgb);
        // Alfa = metalicidad + 2 x sombra propia del relieve (gbuffer_surface.glsl).
        // Negativo = con lightmap (gbuffer_surface.glsl): mismo empaquetado.
        float packed_a = material_sample.a < 0.0 ? -material_sample.a - 0.5 : material_sample.a;
        float self_shadow_level = floor(packed_a * 0.5);
        s.metallic = packed_a - 2.0 * self_shadow_level;
        s.sun_light = 1.0 - self_shadow_level / 31.0;
        // Con lightmap, gbuffer_surface.glsl suma en este canal la luz rebotada
        // horneada: el path tracing ya traza esos rebotes, asi que se contaba
        // dos veces (superficies lavadas). Se pierde la emision propia de lo
        // que lleva lightmap y ademas brilla (raro) hasta separar los canales.
        s.emission = material_sample.a < 0.0 ? vec3(0.0) : material_sample.rgb;
        s.model = decodeShading(texelFetch(g_shading, pixel, 0), s.normal);
        s.geometric = gbufferGeometricNormal(pixel, position, s.normal);

        vec3 v = normalize(camera.position.xyz - position);
        // La normal del normal map puede mirar de espaldas a la camara.
        if (dot(s.normal, v) < 0.0) {
            s.normal = normalize(s.normal + v * (0.01 - dot(s.normal, v)));
        }

        // De lejos la camara dibuja una malla simplificada (el terreno sobre todo) y
        // los rayos tienen la completa: el punto del G-buffer cae metros por dentro
        // de ella y todo lo que sale de ahi choca con la propia ladera (manchas
        // negras en las montanas). Se busca ese punto en la escena de rayos, en la
        // misma linea de vision. (Las briznas no estan en ella; de las hojas hay
        // otra copia, quieta.)
        float seen_at = distance(position, camera.position.xyz);
        if (seen_at > kFarStart && s.model.model != kShadingGrass && s.model.model != kShadingSubsurface) {
            float slack = kFarSlack * seen_at;
            RtHit real;
            if (traceRay(position + v * slack, -v, 2.0 * slack, real) && real.front_face) {
                s.position = real.position;
                s.geometric = real.normal;
            }
        }

        // En tiempo real, varios caminos por pixel si se piden (params.y = -n):
        // salen del mismo punto y se promedian; a Ray Reconstruction le llega
        // la mitad de ruido con cuatro.
        Surface first = s;
        vec3 first_view = v;
        // Oclusion del material (los huecos entre piedras del mapa, el pie de
        // la hierba, que no esta en la escena de rayos): los rayos solo ven la
        // malla. Tapa lo que llega de alrededor, no el sol. Las hojas no: su
        // copa si se traza entera.
        bool traced_crown = s.model.model == kShadingSubsurface && shadingThickness(s.model) < 0.2;
        float material_ao = traced_crown ? 1.0 : clamp(albedo_sample.a, 0.0, 1.0);
        int paths = realtime ? max(int(-push.params.y + 0.5), 1) : 1;
        vec3 paths_radiance = vec3(0.0);
        float sky_visibility = 0.0;
        int max_bounces = int(push.params.z);
        for (int path = 0; path < paths; ++path) {
        s = first;
        v = first_view;
        vec3 radiance = s.emission;
        vec3 throughput = vec3(1.0);
        // El rebote menos apretado del camino ("Filter Glossy" de Cycles, a 1
        // de fabrica): tras un rebote difuso, el brillo de lo siguiente se ve
        // borroso. Un casco pulido visto por el rebote de un muro no aporta
        // nada que se distinga, y era de donde salian los puntos blancos.
        float widest = 1e9;
        float travelled = distance(first.position, camera.position.xyz);

        for (int bounce = 0; bounce <= max_bounces; ++bounce) {
            vec3 direct = directLight(s, v);
            // Lo indirecto (a partir del primer rebote) con tope: sin
            // "luciernagas" de caminos improbables.
            vec3 contribution = throughput * direct;
            if (bounce > 0) {
                contribution *= min(1.0, kFireflyClamp / max(luminance(contribution), 1e-4));
            }
            radiance += contribution;
            if (bounce == max_bounces) {
                break;
            }

            vec3 direction;
            vec3 weight;
            float pdf;
            int lobe;
            if (!sampleBrdf(s, v, direction, weight, pdf, lobe)) {
                break;
            }
            throughput *= weight;
            // (Con sus rebotes: un hueco claro se tapa menos que uno oscuro.)
            if (bounce == 0) throughput *= material_ao / max(vec3(1.0) - s.albedo * (1.0 - material_ao), vec3(0.05));
            widest = min(widest, pdf);
            // Una direccion por debajo de la cara real (el normal map la
            // inclina) chocaria con la propia superficie: se dobla justo por
            // encima, como en rt_gi.comp.
            vec3 side = s.geometric;
            float below = dot(direction, side);
            if (lobe == kLobeSpecular) {
                // Un reflejo que sale por detras de la cara real trae luz que
                // alli no llega (el mismo horizonte que lighting_body.glsl).
                // La normal de la hierba es casi la del suelo: las briznas que
                // miran a la camara reflejaban el cielo que tienen detras y el
                // prado a contraluz salia gris.
                float horizon = clamp(1.0 + below, 0.0, 1.0);
                throughput *= horizon * horizon;
            } else if (below < 0.0 && thinLeaf(s.model)) {
                // Le entra por la otra cara: el rayo sale por alli.
                side = -side;
                below = -below;
            }
            if (below < 0.02) {
                direction = normalize(direction + side * (0.02 - below));
            }

            // Ruleta rusa desde el tercer rebote.
            if (bounce >= 2) {
                float survive = clamp(max(throughput.r, max(throughput.g, throughput.b)), 0.05, 0.95);
                if (random01() > survive) {
                    break;
                }
                throughput /= survive;
            }

            vec3 origin = s.position + side * (0.01 + (0.0005 + lights.rain.w * 1.5) * length(s.position - camera.position.xyz));
            RtHit hit;
            if (!traceBounce(origin, direction, kMaxDistance, hit)) {
                if (bounce == 0) sky_visibility += 1.0;
                vec3 sky = throughput * skyRadiance(s.position, direction, widest);
                radiance += sky * min(1.0, kFireflyClamp / max(luminance(sky), 1e-4));
                break;
            }
            // Lo que mide el haz al llegar: el pixel y lo que se abre el rebote menos
            // apretado (un reflejo nitido ve las fotos del suelo; uno difuso, su media).
            travelled += hit.distance;
            rt_width = 0.0012 * travelled + hit.distance * min(0.35 * inversesqrt(max(widest, 1e-3)), 0.6);
            s = hitSurface(hit, 0.0);
            v = -direction;
            // (El relieve de la foto del suelo puede mirar de espaldas al rayo.)
            float facing = dot(s.normal, v);
            if (facing < 0.01) s.normal = normalize(s.normal + v * (0.01 - facing));
            if (widest < 1.0) {  // (Cycles: alfa minimo = raiz(1 - pdf) / 2)
                s.roughness = max(s.roughness, sqrt(0.5 * sqrt(1.0 - widest)));
            }
            vec3 emitted = throughput * s.emission;
            radiance += emitted * min(1.0, kFireflyClamp / max(luminance(emitted), 1e-4));
        }
        paths_radiance += radiance;
        }
        vec3 radiance = paths_radiance / float(paths);
        sky_visibility /= float(paths);

        if (realtime) {
            bool broken = any(isnan(radiance)) || any(isinf(radiance));
            imageStore(output_image, pixel, vec4(broken ? vec3(0.0) : min(radiance, vec3(65000.0)), sky_visibility));
            return;
        }
        if (push.previous_view_projection[1].w < 0.5) radiance = applyFog(radiance, position, sky_visibility);
        if (!any(isnan(radiance)) && !any(isinf(radiance))) {
            accumulated += vec4(radiance, 1.0);
        }
        imageStore(accumulation, pixel, accumulated);
    }

    vec3 average = accumulated.w > 0.0 ? accumulated.rgb / accumulated.w : vec3(0.0);
    // Las nubes de delante, sobre la media (tienen su propia historia). En
    // tiempo real las pone la iluminacion.
    if (push.previous_view_projection[1].w > 0.5) average = throughAir(average, position, uv);
    if (lights.clouds.x > 0.5) {
        vec3 to_point = position - camera.position.xyz;
        float distance_to_point = max(length(to_point), 1.0e-4);
        float mean;
        vec4 clouds = cloudLayer(clouds_map, uv - camera.jitter.xy * 0.5, distance_to_point, mean);
        vec4 grid = push.previous_view_projection[1];
        if (grid.w > 0.5 && clouds.a < 0.999) {
            // Con el aire que hay hasta ellas (airBeforeCloud, lighting_body.glsl).
            vec3 ray_direction = to_point / distance_to_point;
            bool carries_fog = grid.z > 0.5;
            float beyond = carries_fog && mean > grid.x
                               ? fogAmount(ray_direction, mean, max(push.previous_view_projection[3].x, grid.x))
                               : 0.0;
            vec4 air = airBefore(volumetric_map, uv, mean, grid.x, grid.y, beyond);
            if (carries_fog) air = airOverhead(air, ray_direction.y, push.previous_view_projection[3].w);
            clouds.rgb = clouds.rgb * air.a + air.rgb * (1.0 - clouds.a);
        }
        average = average * clouds.a + clouds.rgb;
    }
    // a: 0, como lighting.frag en la vista principal (el path tracing solo
    // dibuja en ella): ahi empieza la mascara reactiva de los transparentes.
    imageStore(output_image, pixel, vec4(average, 0.0));
}
