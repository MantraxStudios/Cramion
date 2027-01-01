// Cuerpo de lighting.frag y lighting_mobile.frag (ver lighting.frag).

// Pasada de iluminacion diferida: lee el G-buffer y acumula todas las luces de
// la escena sobre cada pixel. El coste ya no depende de la geometria, solo de
// la resolucion y del numero de luces.
//
// La posicion del mundo NO viene del G-buffer: se reconstruye a partir del
// depth de 32 bits deshaciendo view-projection. Guardarla en un attachment
// RGBA16F daba saltos de ~0.03 unidades, y como la atenuacion depende de la
// distancia al cuadrado, esos saltos se veian como bandas en los degradados.
//
// El modelo de luz es fisico (PBR metal/rugosidad, como Unreal y glTF):
// difuso lambertiano + especular de Cook-Torrance con GGX, Smith y Fresnel de
// Schlick. Los metales no tienen difuso y tiñen el reflejo con su color.
//
// El ambiente es IBL (image based lighting) del entorno: cielo fisico + suelo,
// regenerado cada frame (IblProbe). El difuso sale de la irradiancia en
// armonicos esfericos; el especular, del cubo prefiltrado por rugosidad y la
// LUT de la BRDF (split-sum de Karis). Todo ello se ocluye con la AO (del
// material) y el SSAO, con rebote multiple.
//
// La luz rebotada entre superficies (GI) sale de ssgi.frag: se suma al
// difuso y su visibilidad de cielo ocluye el IBL a gran escala.
//
// La salida es HDR lineal (RGBA16F): el tono, la exposicion, el bloom y la
// gamma se aplican despues, en composite.frag.

// Deben coincidir con scene::kMaxPointLights, kMaxSpotLights,
// kShadowCascadeCount, kMaxShadowedSpotLights, kMaxShadowedPointLights y
// kPointShadowFaceCount.
const int kMaxPointLights = 32;
const int kMaxSpotLights = 8;
const int kShadowCascadeCount = 4;
const int kMaxShadowedSpotLights = 8;
const int kMaxShadowedPointLights = 8;
const int kPointShadowFaceCount = 6;

struct PointLightGpu {
    vec4 position_range;    // xyz = posicion, w = alcance
    vec4 color_intensity;   // rgb = color (lineal), a = intensidad
    vec4 shadow;            // x   = hueco de sombra (-1 = sin sombra), y = fuerza (0..1)
};

struct SpotLightGpu {
    vec4 position_range;       // xyz = posicion,  w = alcance
    vec4 direction_intensity;  // xyz = direccion, w = intensidad
    vec4 color_inner;          // rgb = color (lineal), a = cos del angulo interior
    vec4 outer_shadow;         // x   = cos del angulo exterior, y = hueco de sombra (-1 = sin), z = fuerza
};

// Sondas de reflexion colocadas (PlacedProbeGpu, kMaxPlacedProbes; la capa
// de params.x es la del binding 31).
#include "placed_probe_types.glsl"

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;
    uvec4 motion;  // z = 1: vista principal (el alfa es la mascara reactiva del TAA)
                   // w = rango de profundidad del arma en primera persona (bits de un float, 0 = no hay)
} camera;

layout(set = 0, binding = 1) uniform sampler2D g_albedo;
layout(set = 0, binding = 2) uniform sampler2D g_normal;
layout(set = 0, binding = 3) uniform sampler2D g_depth;

layout(set = 0, binding = 4) uniform LightBuffer {
    vec4 sun_direction_intensity;  // xyz = direccion de los rayos, w = intensidad
    vec4 sun_color_ambient;        // rgb = color del sol,          a = intensidad ambiental
    vec4 ambient_color;            // rgb = color ambiental
    vec4 sky_sun;                  // xyz = hacia el sol,  w = luz de dia (0..1)
    vec4 sky_moon;                 // xyz = hacia la luna, w = crepusculo (0..1)
    ivec4 counts;                 // x = puntuales, y = focos, z = SSAO, w = GI
    PointLightGpu points[kMaxPointLights];
    SpotLightGpu spots[kMaxSpotLights];
    vec4 probes[2];                // cubos de la sonda: xyz = centro, w = peso (0 = sin usar)
    vec4 clouds;                   // x = 1 si hay nubes volumetricas; y, z = niebla (densidad, caida)
    vec4 environment;              // z = largo de las sombras de contacto (m, 0 = no); x = 1 si el cielo es el mapa HDR (environment_hdr),
                                   // y = 1 si esta vista lleva el volumen del aire (volumetric_map)
    vec4 rain;                     // (rt_common.glsl)
    vec4 flood;
    vec4 cloud_shadow;             // sombra de las nubes: xy = centro de los mapas (x, z), z = lado del cercano (m; 0 = no), w = del lejano
    vec4 rt_shadows;               // x = 1 luces locales + 2 sol si rt_shadow_mask vale, y = vision nocturna (0..0.9)
    vec4 sky_map;                  // oclusion del cielo desde arriba: xy esquina (x, z), z lado (m), w = 1 si vale
    vec4 sky_map_depth;            // x = altura desde la que se mira (m), y = profundidad que cubre (m),
                                   // w = sombras del sol: 0 cascadas, 1 sol en las sondas, 2 lightmap
    vec4 probe_trust;              // x/y = confianza en el cubo 0/1 de la sonda (0..1), z = 1 los lightmaps
                                   // llevan la irradiancia, w = SSAO sobre lo horneado (0..1)
    vec4 sky_tint;                 // rgb = tinte del disco solar (lineal), w = peso del degradado del Sky (0 = fisico)
    vec4 fog_range;                // niebla por altura: x = desde (m), y = hasta (m), z = perspectiva aerea, w = altura base (m, de la escena)
    uvec4 light_tiles;             // luces puntuales por teselas: xy = pixeles de una tesela, zw = columnas y filas (z = 0: sin teselas)
    uvec4 point_tiles[576];        // un bit por luz puntual en cada tesela (64 x 36 teselas, 4 por uvec4; GpuTypes.h)
    uvec4 placed_info;             // sondas de reflexion colocadas: x = cuantas hay en placed[]
    PlacedProbeGpu placed[kMaxPlacedProbes];
    vec4 air_volume;               // volumen del aire: x = alcance (m), y = rebanadas, z = 1 si lleva la niebla por altura
    vec4 fog_color;                // rgb = color de la niebla por altura (lineal)
    vec4 plant_shadow[6];          // sombra del sol de las plantas (plant_shadow.glsl)
} lights;

// Mapa de sombras en cascada. El muestreador compara por hardware: devuelve
// directamente "cuanta luz llega", ya filtrado bilinealmente (PCF 2x2 gratis).
layout(set = 0, binding = 5) uniform sampler2DArrayShadow shadow_map;
// Las mismas cascadas sin comparar (profundidad guardada): la busqueda de lo
// que tapa de las sombras suaves (PCSS).
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 24) uniform sampler2DArray shadow_depth;
#endif
// Sombras por rayos (rt_shadows.comp, ya acumuladas en el tiempo por
// rt_shadow_temporal.comp): por pixel, las 4 luces que mas aportan, cada canal
// = (luz + 1) << 10 | visibilidad (0..1023).
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 25) uniform usampler2D rt_shadow_mask;
#endif

layout(set = 0, binding = 6) uniform ShadowBuffer {
    mat4 light_view_projection[kShadowCascadeCount];
    vec4 split_distances;    // donde acaba cada cascada, en distancia de vista
    vec4 texel_world_sizes;  // cuanto mide un texel de cada cascada en el mundo
    vec4 params;             // x = resolucion, y = intensidad, z = depurar, w = mezcla
    mat4 far_view_projection[4];  // sombras lejanas (far_shadows.glsl)
    vec4 far_texels;
    vec4 far_params;
} shadows;
#define FAR_SHADOW_MAP shadow_map
#include "far_shadows.glsl"

// Sombras de las luces locales. Mismo tipo de muestreador que las cascadas:
// los focos tienen una capa cada uno y las luces puntuales seis consecutivas
// (una por cara del cubo, capa = hueco * 6 + cara).
layout(set = 0, binding = 7) uniform sampler2DArrayShadow spot_shadow_maps;
layout(set = 0, binding = 8) uniform sampler2DArrayShadow point_shadow_maps;

layout(set = 0, binding = 9) uniform LocalShadowBuffer {
    mat4 spot_view_projection[kMaxShadowedSpotLights];
    mat4 point_view_projection[kMaxShadowedPointLights * kPointShadowFaceCount];
    vec4 spot_params[kMaxShadowedSpotLights];    // x = texel en el mundo por unidad de distancia
    vec4 point_params[kMaxShadowedPointLights];  // x = texel por unidad de distancia, y = fundido
    vec4 params;  // x = resolucion focos, y = resolucion puntuales, z = intensidad
} local_shadows;

// Oclusion ambiental de pantalla: r = AO, g = profundidad lineal de vista.
layout(set = 0, binding = 10) uniform sampler2D ssao_map;

// Radiancia del cielo en todas las direcciones (sky_lut.frag).
layout(set = 0, binding = 11) uniform sampler2D sky_lut;

// rgb = emision (radiancia HDR lineal), a = metalicidad.
layout(set = 0, binding = 12) uniform sampler2D g_material;

// --- IBL ---
// Entorno prefiltrado: el mip k corresponde a rugosidad k / (mips - 1).
layout(set = 0, binding = 13) uniform samplerCube environment_map;
// Split-sum: (escala, sesgo) de F0 para cada (NdotV, rugosidad).
layout(set = 0, binding = 14) uniform sampler2D brdf_lut;
// Irradiancia difusa en armonicos esfericos, ya dividida por pi.
layout(set = 0, binding = 15) readonly buffer Irradiance {
    vec4 coefficients[9];
    vec4 clear_sky[9];  // la del cielo despejado
    vec4 clouds[9];     // lo que ponen y quitan las nubes: ya va en coefficients
} irradiance_sh;

// Iluminacion global de pantalla, a media resolucion: rgb = luz rebotada,
// a = visibilidad del cielo.
layout(set = 0, binding = 16) uniform sampler2D gi_map;

// Reflejos de pantalla (ssr.frag): rgb = color reflejado, a = confianza.
layout(set = 0, binding = 17) uniform sampler2D ssr_map;

// Sonda de reflexion (ReflectionProbe): la escena vista desde lights.probes[i].xyz,
// prefiltrada por rugosidad como environment_map. a = distancia de la sonda a
// lo que se ve en cada direccion. Dos cubos: la captura nueva se funde con la
// anterior. En el modo compatible no hay sonda de la camara: el binding 18
// lleva el cubo de la sonda colocada del frame (placed_probes.glsl,
// PLACED_PROBE_SINGLE; VulkanRenderer::bindCompatPlacedProbe).
layout(set = 0, binding = 18) uniform samplerCube reflection_probe_0;
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 19) uniform samplerCube reflection_probe_1;
#endif

// Nubes volumetricas (cloud_resolve.comp), a media resolucion y con la
// distancia a la que estan: cloud_layer.glsl.
layout(set = 0, binding = 20) uniform sampler2DArray clouds_map;
#include "cloud_layer.glsl"

// Mapa de entorno HDR equirectangular (EnvironmentMap), si la escena trae uno:
// sustituye al cielo fisico. u = atan(z, x) / 2pi + 0.5, v = acos(y) / pi.
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 21) uniform sampler2D environment_hdr;
#endif

// El aire entre la camara y cada punto (volumetric_froxels.comp): niebla,
// polvo y volumenes de niebla ya iluminados, en rebanadas.
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 22) uniform sampler3D volumetric_map;
#include "air_volume.glsl"
#endif

// Sombra de las nubes (cloud_shadow.comp): cuanta luz del sol las pasa, en dos
// cuadrados del suelo centrados en la camara (cerca y lejos).
layout(set = 0, binding = 23) uniform sampler2DArray cloud_shadow_map;
// Modelo de sombreado de Disney: r = modelo, gba = parametros (disney_brdf.glsl).
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 26) uniform sampler2D g_shading;
#endif
// Oclusion del cielo vista desde arriba (sin trazado de rayos): profundidad de
// solo el terreno y de todo (terreno, escenario, arboles), alrededor de la
// camara.
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 27) uniform sampler2D sky_map_terrain;
layout(set = 0, binding = 28) uniform sampler2D sky_map_scene;
#endif
// Luces locales por clusteres (29 = cabecera y luces, 30 = listas): todas las
// que tocan la vista y no caben en lights.points / lights.spots.
#define CLUSTER_SET 0
#define CLUSTER_LIGHTS_BINDING 29
#define CLUSTER_GRID_BINDING 30
#include "light_clusters.glsl"

// Sondas de reflexion colocadas (ReflectionProbeBox): sus cubos horneados,
// prefiltrados por rugosidad como environment_map (una capa por sonda;
// lights.placed[i].params.x dice cual). No en el modo compatible (alli, una
// sola en el binding 18).
#ifndef CRAMION_COMPAT
layout(set = 0, binding = 31) uniform samplerCubeArray placed_probe_cubes;
// Sombra del sol de las plantas y la hierba alta: no estan en las cascadas ni
// en la escena de rayos (TerrainPass::recordGrassShadow).
layout(set = 0, binding = 32) uniform sampler2DArrayShadow plant_shadow_map;
// El reflejo de la capa de barniz por rayos (rt_reflections.comp, kCoat): rgb y, en
// a, la distancia a lo reflejado (0 = sin trazar). Vale con lights.air_volume.w = 1.
layout(set = 0, binding = 34) uniform sampler2D coat_reflection;

// Profundidad y normal de cada texel de gi_map, juntas (gi_guide.comp).
#include "gi_guide.glsl"
layout(set = 0, binding = 35) uniform usampler2D gi_guide;
#include "plant_shadow.glsl"
#endif

// Iluminacion ligera: sin las sombras suaves de contacto del sol (PCSS: 28
// lecturas del mapa por pixel), sin la oclusion del cielo desde arriba (12) y
// sin sombras de contacto. La usan el modo compatible (moviles) y, en PC, el
// presupuesto adaptativo de los equipos de gama baja (pipeline aparte con la
// misma disposicion de descriptores: VulkanRenderer elige uno u otro).
#ifdef CRAMION_COMPAT
const bool kLite = true;
#else
layout(constant_id = 0) const bool kLite = false;
#endif
// Movil en Baja (pipeline aparte, LightingPass::mobilePipeline): mobileMain()
// en lugar de todo lo de abajo. Lambert + un brillo del sol, el cielo (SH), un
// reflejo del entorno, luces puntuales sin sombra y niebla. El shader completo
// necesitaba tantos registros que una Mali de gama baja tardaba ~15 ms en
// 400x250 pixeles.
layout(constant_id = 1) const bool kMobile = false;

// Luz del sol que dejan pasar las nubes en ese punto.
float cloudShadow(vec3 world_position, vec3 to_sun) {
    return cloudSunlight(cloud_shadow_map, lights.cloud_shadow, world_position, to_sun);
}

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

const float kPi = 3.14159265;

// Modelo de material de Disney (difuso de Burley, barniz, tela, subsurface,
// anisotropo): comun con el path tracing.
#include "disney_brdf.glsl"

// El modelo de sombreado de este pixel (G-buffer, binding 26); lo usa shade().
ShadingModel surface_model;

// Niveles de mip del cubo de entorno (IblProbe::kEnvironmentMips - 1). La
// sonda de reflexion tiene los mismos (ReflectionProbe::kMips).
const float kEnvironmentMaxLod = 5.0;

// Distancia que se guarda para el cielo en la captura de la sonda: "muy
// lejos" (la correccion de paralaje apenas lo mueve).
const float kProbeSkyDistance = 5000.0;

// Radiancia del disco solar respecto a la iluminancia del sol en la escena.
const float kSunDiskRadiance = 900.0;
const float kSunDiskSin = 0.00873;       // seno de su radio (medio grado)
const float kSunDiskBrighter = 3.0;      // mas pequeno y mas vivo: que siga deslumbrando

// Niebla exponencial por altura: bruma ligera a ras de suelo que se aclara
// hacia arriba. Tenue: el escenario mide ~70 m y es un patio, no un valle.
const float kFogDensity = 0.0018;
const float kFogHeightFalloff = 0.08;

// Colores de depuracion de las cascadas (tecla C), como el modo de
// visualizacion de cascadas de Unreal; el ultimo, las sombras lejanas.
const vec3 kCascadeColors[kShadowCascadeCount + 1] = vec3[](
    vec3(1.0, 0.35, 0.35),
    vec3(0.35, 1.0, 0.40),
    vec3(0.40, 0.55, 1.0),
    vec3(1.0, 0.90, 0.35),
    vec3(0.80, 0.45, 1.0)
);

// sRGB -> lineal. Los colores de los bloques estan pensados para verse en
// pantalla, asi que hay que linealizarlos antes de iluminar.
vec3 toLinear(vec3 color) {
    return pow(color, vec3(2.2));
}

// Profundidad lineal (distancia de vista) a partir del depth, deshaciendo solo
// la proyeccion: z = (P[3][2] - d P[3][3]) / (P[2][2] - d P[2][3]) (en
// perspectiva, P[3][2] / (d + P[2][2]); asi vale tambien la ortografica).
//
// Hacerlo con la inversa completa de view-projection sumaba el error de
// redondeo de la matriz al del propio depth: a 100 bloques la posicion salia
// desplazada varios centimetros, mas que los umbrales del SSAO, y las caras
// superiores lejanas se "tapaban a si mismas" con un ruido de puntos negros.
float linearDepth(float depth) {
    return (camera.projection[3][2] - depth * camera.projection[3][3]) / (camera.projection[2][2] - depth * camera.projection[2][3]);
}

// Posicion en espacio de vista.
vec3 viewFromDepth(vec2 uv, float depth) {
    float z = linearDepth(depth);
    vec2 ndc = uv * 2.0 - 1.0;
    // Con el desplazamiento del centro ([2][0], [2][1]): cada ojo de un casco
    // de VR tiene un campo de vision asimetrico (y el TAA mueve el centro con
    // su jitter). Sin el, en VR todo salia desplazado y la luz se ennegrecia.
    // Forma general (perspectiva y ortografica): w del clip = P[2][3] z_v +
    // P[3][3] con z_v = -z. En perspectiva es lo de siempre, (ndc + P[2][.]) z / P[.][.].
    float w = camera.projection[3][3] - camera.projection[2][3] * z;
    return vec3((ndc.x * w + camera.projection[2][0] * z - camera.projection[3][0]) / camera.projection[0][0],
                (ndc.y * w + camera.projection[2][1] * z - camera.projection[3][1]) / camera.projection[1][1], -z);
}

// De coordenadas de pantalla + depth a mundo. La vista es una rotacion y una
// traslacion: su inversa es la traspuesta de la rotacion mas la posicion de
// la camara, sin perdida de precision.
vec3 worldFromDepth(vec2 uv, float depth) {
    return camera.position.xyz + transpose(mat3(camera.view)) * viewFromDepth(uv, depth);
}

// Atenuacion fisica (1/d^2) con un corte suave al llegar al alcance de la luz,
// para que no aparezca un borde duro donde la luz deja de evaluarse.
float attenuation(float distance_to_light, float range) {
    float ratio = distance_to_light / max(range, 0.0001);
    float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
    return (window * window) / (distance_to_light * distance_to_light + 1.0);
}

// Normal guardada en octaedro (ver encodeNormal() en geometry.frag).
vec3 decodeNormal(vec2 e) {
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    float t = max(-n.y, 0.0);
    n.x += n.x >= 0.0 ? -t : t;
    n.z += n.z >= 0.0 ? -t : t;
    return normalize(n);
}

// Distribucion de microfacetas GGX (Trowbridge-Reitz).
float distributionGgx(float n_dot_h, float alpha) {
    float alpha2 = alpha * alpha;
    float d = n_dot_h * n_dot_h * (alpha2 - 1.0) + 1.0;
    return alpha2 / (kPi * d * d);
}

// Visibilidad de Smith-GGX con correlacion de altura (ya dividida por
// 4 * NdotL * NdotV).
float visibilitySmith(float n_dot_v, float n_dot_l, float alpha) {
    float alpha2 = alpha * alpha;
    float ggx_v = n_dot_l * sqrt(n_dot_v * n_dot_v * (1.0 - alpha2) + alpha2);
    float ggx_l = n_dot_v * sqrt(n_dot_l * n_dot_l * (1.0 - alpha2) + alpha2);
    return 0.5 / max(ggx_v + ggx_l, 0.00001);
}

vec3 fresnelSchlick(float cosine, vec3 f0) {
    float m = 1.0 - cosine;
    float m2 = m * m;
    return f0 + (1.0 - f0) * (m2 * m2 * m);
}

// BRDF completa para una luz. Las intensidades de las luces de la escena ya
// llevan el factor pi incluido (el difuso es albedo * radiancia * NdotL), asi
// que el especular se multiplica por pi para quedar en la misma escala.
// `f0`: reflectancia a incidencia normal (la del material si es dielectrico,
// su color si es metal).
// `energy`: compensacion de dispersion multiple (ver energyCompensation).
// `light_size`: tangente del radio angular de la luz (el sol: 0.0047). Una
// luz con tamano no hace un brillo infinitamente pequeno en una superficie
// pulida: se ensancha la distribucion y se normaliza (Karis 2013), sin
// puntos blancos que parpadean.
vec3 shade(vec3 light_direction, vec3 radiance, vec3 normal, vec3 view_direction, vec3 albedo,
           float roughness, float metallic, vec3 f0, vec3 energy, float light_size) {
    return radiance * disneyBrdf(surface_model, normal, view_direction, light_direction, albedo, roughness, metallic,
                                 f0, energy, light_size);
}

// Irradiancia difusa (ya / pi) del entorno para una normal.
vec3 irradianceSh(vec3 n) {
    vec3 result = irradiance_sh.coefficients[0].rgb * 0.282095;
    result += irradiance_sh.coefficients[1].rgb * 0.488603 * n.y;
    result += irradiance_sh.coefficients[2].rgb * 0.488603 * n.z;
    result += irradiance_sh.coefficients[3].rgb * 0.488603 * n.x;
    result += irradiance_sh.coefficients[4].rgb * 1.092548 * n.x * n.y;
    result += irradiance_sh.coefficients[5].rgb * 1.092548 * n.y * n.z;
    result += irradiance_sh.coefficients[6].rgb * 0.315392 * (3.0 * n.z * n.z - 1.0);
    result += irradiance_sh.coefficients[7].rgb * 1.092548 * n.x * n.z;
    result += irradiance_sh.coefficients[8].rgb * 0.546274 * (n.x * n.x - n.y * n.y);
    return max(result, vec3(0.0));
}

// El cielo que refleja una superficie cuando no hay ni rayos ni sonda, con sus
// nubes (el cubo no las lleva): nitidas en lo pulido (cloud_dome.comp) y, en lo
// aspero, que ve medio cielo a la vez, lo que cambian la luz de esa direccion.
vec3 skyReflection(vec3 world_position, vec3 reflected, float roughness) {
    vec3 sky = textureLod(environment_map, reflected, roughness * kEnvironmentMaxLod).rgb;
#ifndef CRAMION_COMPAT
    if (lights.clouds.x > 0.5) {
        float wide = smoothstep(0.3, 0.8, roughness);
        vec3 sharp = sky;
        if (wide < 1.0 && reflected.y > 0.0) {
            vec4 seen = cloudDome(cloud_shadow_map, world_position, reflected, smoothstep(0.05, 0.3, roughness));
            // (Justo en el horizonte empieza el suelo del cubo: sin escalon.)
            sharp = mix(sky, sky * seen.a + seen.rgb, smoothstep(0.0, 0.02, reflected.y));
        }
        if (wide > 0.0) {
            vec3 n = reflected;
            vec3 change = irradiance_sh.clouds[0].rgb * 0.282095;
            change += irradiance_sh.clouds[1].rgb * 0.488603 * n.y;
            change += irradiance_sh.clouds[2].rgb * 0.488603 * n.z;
            change += irradiance_sh.clouds[3].rgb * 0.488603 * n.x;
            change += irradiance_sh.clouds[4].rgb * 1.092548 * n.x * n.y;
            change += irradiance_sh.clouds[5].rgb * 1.092548 * n.y * n.z;
            change += irradiance_sh.clouds[6].rgb * 0.315392 * (3.0 * n.z * n.z - 1.0);
            change += irradiance_sh.clouds[7].rgb * 1.092548 * n.x * n.z;
            change += irradiance_sh.clouds[8].rgb * 0.546274 * (n.x * n.x - n.y * n.y);
            sky = max(sky + change, vec3(0.0));
        }
        sky = mix(sharp, sky, wide);
    }
#endif
    return sky;
}

// -----------------------------------------------------------------------------
// Sombras en cascada
// -----------------------------------------------------------------------------

// Una muestra del mapa, desplazada (u, v) texeles. El muestreador ya compara y
// filtra bilinealmente, asi que cada llamada cubre 2x2 texeles.
float shadowTap(sampler2DArrayShadow map, vec2 base_uv, float u, float v, float texel_uv,
                float layer, float depth) {
    return texture(map, vec4(base_uv + vec2(u, v) * texel_uv, layer, depth));
}

// PCF de tienda (tent) de 3x3 resuelto con solo 4 muestras, aprovechando que el
// hardware ya interpola: se colocan las muestras en posiciones fraccionarias y
// se ponderan para reproducir exactamente el filtro de 3x3.
//
// Es determinista, asi que no deja grano: la alternativa habitual (disco de
// Poisson rotado por pixel) reparte el error como ruido y necesita un TAA
// detras que lo promedie. Sin TAA, ese ruido se ve, y por eso aqui no se usa.
//
// Lo comparten las cascadas y las luces locales: solo cambia el mapa, su
// resolucion y la capa.
float optimizedPcf(sampler2DArrayShadow map, float map_size, vec2 uv, float depth, float layer) {
    float texel_uv = 1.0 / map_size;

    vec2 uv_texels = uv * map_size;
    vec2 base_texel = floor(uv_texels + 0.5);

    // Posicion dentro del texel: define los pesos de la tienda.
    float s = uv_texels.x + 0.5 - base_texel.x;
    float t = uv_texels.y + 0.5 - base_texel.y;

    vec2 base_uv = (base_texel - 0.5) * texel_uv;

    float uw0 = 3.0 - 2.0 * s;
    float uw1 = 1.0 + 2.0 * s;
    float u0 = (2.0 - s) / uw0 - 1.0;
    float u1 = s / uw1 + 1.0;

    float vw0 = 3.0 - 2.0 * t;
    float vw1 = 1.0 + 2.0 * t;
    float v0 = (2.0 - t) / vw0 - 1.0;
    float v1 = t / vw1 + 1.0;

    float sum = 0.0;
    sum += uw0 * vw0 * shadowTap(map, base_uv, u0, v0, texel_uv, layer, depth);
    sum += uw1 * vw0 * shadowTap(map, base_uv, u1, v0, texel_uv, layer, depth);
    sum += uw0 * vw1 * shadowTap(map, base_uv, u0, v1, texel_uv, layer, depth);
    sum += uw1 * vw1 * shadowTap(map, base_uv, u1, v1, texel_uv, layer, depth);

    return sum / 16.0;
}

// Sombra del sol con penumbra de verdad (PCSS, "percentage-closer soft
// shadows", como las sombras de contacto de Unreal y HDRP). El sol mide 0.53
// grados: la penumbra mide la distancia entre lo que tapa y el suelo por
// tan(0.53) (~1 cm por metro). Nitida al pie de un poste y suave la sombra de
// la copa de un arbol o de un tejado.
//   1. Busqueda: la profundidad media de lo que tapa alrededor del punto.
//   2. Filtro: PCF con el tamano de esa penumbra (disco de Vogel; el giro
//      cambia por pixel y frame con el TAA, fijo sin el).
const float kSunDiameterTan = 0.00925;

// Disco de Vogel: el punto i, a sqrt(i + 0.5) del centro y girado i veces el
// angulo aureo. En tabla: entre la sombra del sol y la del cielo son hasta 56
// puntos por pixel, cada uno con su seno, su coseno y su raiz.
const vec2 kVogel[32] = vec2[](
    vec2(0.707107, 0.000000), vec2(-0.903089, 0.827303), vec2(0.138232, -1.575085), vec2(1.138285, 1.484691),
    vec2(-2.088893, -0.369496), vec2(1.978782, -1.258739), vec2(-0.661864, 2.462100), vec2(-1.262246, -2.430378),
    vec2(2.738569, 1.000121), vec2(-2.849024, 1.176036), vec2(1.373418, -2.934914), vec2(1.014921, 3.235728),
    vec2(-3.058984, -1.772744), vec2(3.588536, -0.788930), vec2(-2.190028, 3.115089), vec2(-0.505947, -3.904359),
    vec2(3.106019, 2.617756), vec2(-4.179728, 0.172845), vec2(3.048791, -3.033954), vec2(-0.203976, 4.411167),
    vec2(-2.900934, -3.476289), vec2(4.595400, 0.618305), vec2(-3.893673, 2.709116), vec2(1.063975, -4.729477),
    vec2(2.460920, 4.294633), vec2(-4.810863, -1.534796), vec2(4.673141, -2.159110), vec2(-2.024521, 4.837490),
    vec2(-1.806841, -5.023478), vec2(4.807809, 2.526850), vec2(-5.340266, 1.407677), vec2(3.035444, -4.720813));

// El punto, girado `turn` = (coseno, seno). Para llenar un disco de radio r con
// n puntos: por r / sqrt(n).
vec2 vogelPoint(int index, vec2 turn) {
    vec2 p = kVogel[index];
    return vec2(p.x * turn.x - p.y * turn.y, p.x * turn.y + p.y * turn.x);
}

// El giro de este pixel: otro cada frame con el TAA; fijo sin el.
vec2 vogelTurn(float seed) {
    if (lights.environment.w < 0.0) return vec2(1.0, 0.0);
    vec2 q = gl_FragCoord.xy + seed * lights.environment.w;
    float angle = fract(52.9829189 * fract(dot(q, vec2(0.06711056, 0.00583715)))) * 6.2831853;
    return vec2(cos(angle), sin(angle));
}

#ifndef CRAMION_COMPAT
float softSunShadow(int cascade, vec2 uv, float depth, float texel_world, vec3 normal) {
    float map_size = shadows.params.x;
    float texel_uv = 1.0 / map_size;
    // Proyeccion ortografica: cuanto cambia la profundidad por metro hacia el sol.
    mat4 m = shadows.light_view_projection[cascade];
    vec3 row_x = vec3(m[0][0], m[1][0], m[2][0]);
    vec3 row_y = vec3(m[0][1], m[1][1], m[2][1]);
    vec3 row_z = vec3(m[0][2], m[1][2], m[2][2]);
    float depth_per_meter = max(length(row_z), 1e-6);
    float uv_per_meter = 1.0 / max(texel_world * map_size, 1e-6);
    // Radio maximo de la busqueda y de la penumbra, en texeles: 32 hasta 2048
    // y menos por encima. Las muestras son fijas: con 4096 u 8192 la misma
    // penumbra ocupaba 2-4 veces mas texeles, las 16 muestras quedaban con
    // huecos de 10-15 texeles entre ellas y el borde salia punteado y
    // parpadeaba (mas resolucion se veia peor). Por encima de 2048 la sombra
    // es mas nitida en vez de mas ruidosa.
    float max_texels = 32.0 * min(1.0, 2048.0 / map_size);

    // Plano del receptor: cada muestra del disco se compara con la
    // profundidad que tiene la superficie EN SU SITIO, no con la del centro.
    // En una ladera, las muestras de un lado miden su propia superficie mas
    // cerca del sol: comparadas con el centro "tapaban" y la penumbra de un
    // arbol o de un tejado salia mas oscura, ancha y a manchas. Con la
    // proyeccion ortografica M = S R, la normal del plano en el espacio del
    // mapa es (M n) / s^2 por eje; uv = ndc / 2 + 1/2.
    vec3 plane = vec3(dot(row_x, normal) / max(dot(row_x, row_x), 1e-12),
                      dot(row_y, normal) / max(dot(row_y, row_y), 1e-12),
                      dot(row_z, normal) / max(dot(row_z, row_z), 1e-12));
    vec2 depth_gradient = abs(plane.z) > 1e-9 ? -2.0 * plane.xy / plane.z : vec2(0.0);
    // A ras (el plano casi paralelo a los rayos) se limita: como mucho 1 m de
    // profundidad a lo ancho de la busqueda.
    float max_gradient = depth_per_meter / max(max_texels * texel_uv, 1e-6);
    float gradient_length = length(depth_gradient);
    if (gradient_length > max_gradient) depth_gradient *= max_gradient / gradient_length;

    vec2 turn = vogelTurn(5.588238);

    // 1. Lo que tapa: hasta ~40 m por encima (penumbra de ~37 cm).
    float search_uv = clamp(40.0 * kSunDiameterTan * uv_per_meter, 2.0 * texel_uv, max_texels * texel_uv);
    float blocker_sum = 0.0;
    float blockers = 0.0;
    const int kSearch = 12;
    float search_scale = search_uv * inversesqrt(float(kSearch));
    for (int i = 0; i < kSearch; ++i) {
        vec2 offset = vogelPoint(i, turn) * search_scale;
        float stored = textureLod(shadow_depth, vec3(uv + offset, float(cascade)), 0.0).r;
        float receiver = depth + dot(depth_gradient, offset);
        if (stored < receiver - 1e-5) {
            // Lo que tapa, medido desde el receptor en ese sitio.
            blocker_sum += receiver - stored;
            blockers += 1.0;
        }
    }
    if (blockers < 0.5) {
        return 1.0;  // nada tapa: iluminado
    }
    float blocker_distance = (blocker_sum / blockers) / depth_per_meter;  // metros
    float penumbra_uv = blocker_distance * kSunDiameterTan * uv_per_meter;
    // Penumbra menor que el propio filtro: la sombra dura de siempre.
    if (penumbra_uv < 1.5 * texel_uv) {
        return optimizedPcf(shadow_map, map_size, uv, depth, float(cascade));
    }
    float radius = min(penumbra_uv, max_texels * texel_uv);
    // Mas muestras cuanto mas texeles cubre el disco (16 hasta ~5.5 texeles de
    // radio, 32 como mucho): sin huecos entre las muestras bilineales.
    float radius_texels = radius / texel_uv;
    int taps = clamp(int(radius_texels * radius_texels * 0.5), 16, 32);
    float scale = radius * inversesqrt(float(taps));
    turn = vec2(turn.x * 0.267499 - turn.y * 0.963558, turn.x * 0.963558 + turn.y * 0.267499);  // 1.3 rad mas
    // Primero una de cada cuatro. Si no les llega nada y la busqueda (un disco
    // mayor que este) tampoco encontro un hueco, es sombra entera.
    float lit = 0.0;
    for (int i = 0; i < taps; i += 4) {
        vec2 offset = vogelPoint(i, turn) * scale;
        lit += texture(shadow_map, vec4(uv + offset, float(cascade), depth + dot(depth_gradient, offset)));
    }
    if (lit <= 0.0 && blockers > float(kSearch) - 0.5) return 0.0;
    for (int i = 1; i < taps; i += (i & 3) == 3 ? 2 : 1) {
        vec2 offset = vogelPoint(i, turn) * scale;
        lit += texture(shadow_map, vec4(uv + offset, float(cascade), depth + dot(depth_gradient, offset)));
    }
    return lit / float(taps);
}
#endif

// --- Oclusion del cielo desde arriba (sin trazado de rayos) ---
// Lo que tapa el cielo de un punto suele estar ENCIMA: la copa de los arboles,
// un tejado, un voladizo. La GI de pantalla no lo ve cuando no sale en
// pantalla (mirando al suelo de un bosque, las copas quedan fuera) y el
// sotobosque recibia todo el cielo, como un prado. Se buscan alrededor del
// punto (disco de 8 m) cosas por encima de el que no sean el propio relieve
// (al menos 1 m sobre el terreno de ahi); cada una pesa mas cerca y segun mire
// la normal hacia ella (una pared que da la espalda a la casa no la ve).
float skyMapVisibility(vec3 p, vec3 n) {
#ifdef CRAMION_COMPAT
    return 1.0;
#else
    if (kLite || lights.sky_map.w < 0.5) return 1.0;
    vec2 corner = lights.sky_map.xy;
    float extent = lights.sky_map.z;
    float top = lights.sky_map_depth.x;
    float range = lights.sky_map_depth.y;
    vec2 uv_center = (p.xz - corner) / extent;
    float border = min(min(uv_center.x, uv_center.y), min(1.0 - uv_center.x, 1.0 - uv_center.y));
    float fade = smoothstep(0.04, 0.12, border);
    if (fade <= 0.0) return 1.0;

    vec2 turn = vogelTurn(7.123);
    vec3 origin = p + n * 0.3;
    const int kTaps = 12;
    float blocked = 0.0;
    float total = 0.0;
    for (int i = 0; i < kTaps; ++i) {
        vec2 disk = vogelPoint(i, turn) * inversesqrt(float(kTaps));
        vec2 offset = disk * 8.0;
        vec2 uv = (origin.xz + offset - corner) / extent;
        float scene_top = top - textureLod(sky_map_scene, uv, 0.0).r * range;
        float terrain_depth = textureLod(sky_map_terrain, uv, 0.0).r;
        float above = scene_top - origin.y;
        // Sin terreno ahi (suelo de malla): lo que pase de 1 m sobre el punto.
        bool over_ground = terrain_depth < 0.99999 ? scene_top - (top - terrain_depth * range) > 1.0 : above > 1.0;
        float weight = 1.0 - 0.5 * length(disk);
        total += weight;
        if (above > 0.4 && over_ground) {
            vec3 to_occluder = normalize(vec3(offset.x, above, offset.y));
            blocked += weight * clamp(dot(n, to_occluder) * 0.6 + 0.4, 0.0, 1.0);
        }
    }
    float occlusion = blocked / max(total, 1e-4);
    return 1.0 - 0.85 * occlusion * fade;
#endif
}

// Muestrea una cascada concreta. Devuelve 1 = totalmente iluminado, 0 = en
// sombra.
float sampleCascade(int cascade, vec3 world_position, vec3 normal, float n_dot_l) {
    float texel_world = shadows.texel_world_sizes[cascade];

    // Normal offset bias: en vez de sesgar la profundidad (que despega las
    // sombras del suelo, el "peter panning"), se mueve el punto de muestreo a
    // lo largo de la normal, como mucho poco mas de un texel.
    //
    // El desplazamiento va con el seno del angulo luz-normal: es cero cuando la
    // luz incide de frente (no hay acne posible) y maximo cuando es rasante,
    // que es el unico caso en que hace falta.
    float sin_theta = sqrt(clamp(1.0 - n_dot_l * n_dot_l, 0.0, 1.0));
    // Mas lo que se desvian los LODs (local_shadows.params.w = error del LOD
    // de la camara por metro; 0 sin LODs): la camara puede dibujar el objeto
    // con una malla simplificada unos centimetros por dentro de la del mapa
    // (que ademas puede salirse medio texel). Sin este margen, con muchos
    // objetos (el presupuesto sube el LOD) el objeto se sombreaba a si mismo a
    // manchas que aparecian y desaparecian.
    float lod_error = local_shadows.params.w > 0.0
                          ? texel_world * 0.5 + local_shadows.params.w * length(world_position - camera.position.xyz)
                          : 0.0;
    vec3 offset_position = world_position + normal * (texel_world * (0.35 + 1.1 * sin_theta) + lod_error);

    vec4 light_clip = shadows.light_view_projection[cascade] * vec4(offset_position, 1.0);
    vec3 projected = light_clip.xyz / light_clip.w;
    vec2 uv = projected.xy * 0.5 + 0.5;

    // Fuera del mapa de la cascada no hay informacion: -1 (shadowFactor usa
    // la siguiente). Pasa cuando la cascada se dibujo unos frames antes con
    // otro encuadre (se actualizan por turnos) y la camara giro.
    if (projected.z > 1.0 || projected.z < 0.0 ||
        any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        return -1.0;
    }

    // Cascadas cercanas: sombra suave de contacto (PCSS). Lejanas: PCF de
    // tienda (con un solo muestreo bilineal las cascadas lejanas dejaban el
    // borde en escalera, y al moverse la camara esa escalera "hervia").
#ifndef CRAMION_COMPAT
    if (cascade <= 1 && !kLite) {
        return softSunShadow(cascade, uv, projected.z, texel_world, normal);
    }
#endif
    return optimizedPcf(shadow_map, shadows.params.x, uv, projected.z, float(cascade));
}

// Cuanto del sol se queda dando vueltas dentro de la copa.
const float kCrownScatter = 0.55;

// Este pixel es una hoja (main lo pone antes de pedir sombras): su cara apunta
// a cualquier lado, y apartarse por la normal un texel de medio metro la sacaba
// de la copa, que quedaba plana, sin una hoja a la sombra. Se aparta hacia el
// sol, lo que mide un texel: lo de fuera al sol y lo de dentro no.
bool shadow_leaf = false;
// Lo que mide el texel del ultimo mapa lejano que se leyo (m; 0 = ninguno).
float far_shadow_texel = 0.0;

// Sombras lejanas en una superficie: el nivel mas fino que la cubre, con el
// mismo desplazamiento por la normal que las cascadas (en texeles suyos) y el
// PCF de tienda, fundido con el siguiente en su borde; y lo animado encima.
float farShadowTile(int tile, vec3 world_position, vec3 normal, float sin_theta, out float edge) {
    float texel = shadows.far_texels[tile];
    vec3 coord;
    vec3 away = shadow_leaf ? normalize(-lights.sun_direction_intensity.xyz) * 1.2 : normal * (0.5 + 1.2 * sin_theta);
    if (!farShadowCoord(tile, world_position + away * texel, 0.35 * texel, coord, edge)) {
        edge = 1.0;
        return 1.0;
    }
    return optimizedPcf(shadow_map, shadows.params.x, coord.xy, coord.z, shadows.far_params.w);
}

float farShadow(vec3 world_position, vec3 normal, float n_dot_l) {
    int levels = int(shadows.far_params.x + 0.5);
    if (levels <= 0) return 1.0;
    float sin_theta = sqrt(clamp(1.0 - n_dot_l * n_dot_l, 0.0, 1.0));
    float lit = 1.0;
    for (int i = 0; i < levels; ++i) {
        float edge;
        float here = farShadowTile(i, world_position, normal, sin_theta, edge);
        if (edge >= 1.0) continue;  // fuera de este nivel: el siguiente cubre mas
        lit = here;
        far_shadow_texel = shadows.far_texels[i];
        float blend = smoothstep(0.86, 0.98, edge);
        if (blend > 0.0) {
            float next = 1.0;  // el ultimo se funde con el sol
            if (i + 1 < levels) {
                float next_edge;
                next = farShadowTile(i + 1, world_position, normal, sin_theta, next_edge);
            }
            lit = mix(lit, next, blend);
        }
        break;
    }
    if (shadows.far_params.y > 0.5) {
        float edge;
        lit = min(lit, farShadowTile(kFarShadowAnimated, world_position, normal, sin_theta, edge));
    }
    return lit;
}

// Elige la cascada segun la distancia de vista y mezcla con la siguiente en la
// franja de solape, para que el cambio de resolucion no se vea como una
// costura. Mas alla de la ultima, las sombras lejanas (`far_maps`).
float shadowFactor(vec3 world_position, vec3 normal, float n_dot_l, bool far_maps, out int cascade_index) {
    float view_depth = -(camera.view * vec4(world_position, 1.0)).z;
    float max_distance = shadows.split_distances[kShadowCascadeCount - 1];
    if (view_depth >= max_distance) {
        cascade_index = kShadowCascadeCount;
        return far_maps ? farShadow(world_position, normal, n_dot_l) : 1.0;
    }

    int cascade = kShadowCascadeCount - 1;
    for (int i = 0; i < kShadowCascadeCount; ++i) {
        if (view_depth < shadows.split_distances[i]) {
            cascade = i;
            break;
        }
    }
    cascade_index = cascade;

    float shadow = sampleCascade(cascade, world_position, normal, n_dot_l);
    // Fuera de la elegida (dibujada con el encuadre de hace unos frames): la
    // siguiente, que cubre mas. Antes quedaba iluminado: al girar rapido, una
    // franja sin sombra en el borde de la cascada.
    while (shadow < 0.0 && cascade + 1 < kShadowCascadeCount) {
        ++cascade;
        shadow = sampleCascade(cascade, world_position, normal, n_dot_l);
    }
    if (shadow < 0.0) {
        // Ninguna lo cubre (la camara giro o salto): las lejanas.
        cascade_index = kShadowCascadeCount;
        return far_maps ? farShadow(world_position, normal, n_dot_l) : 1.0;
    }
    cascade_index = cascade;

    float split = shadows.split_distances[cascade];
    float band = split * shadows.params.w;
    if (cascade + 1 < kShadowCascadeCount && view_depth > split - band) {
        float blend = clamp((view_depth - (split - band)) / max(band, 0.0001), 0.0, 1.0);
        float next = sampleCascade(cascade + 1, world_position, normal, n_dot_l);
        if (next >= 0.0) shadow = mix(shadow, next, blend);
    }

    // Al llegar al limite de la ultima cascada se funden con las lejanas (sin
    // ellas, con el sol) en vez de cortarse de golpe.
    float fade = clamp((view_depth - max_distance * 0.85) / (max_distance * 0.15), 0.0, 1.0);
    if (fade <= 0.0) return shadow;
    return mix(shadow, far_maps ? farShadow(world_position, normal, n_dot_l) : 1.0, fade);
}

#ifndef CRAMION_COMPAT
// Sol que se reparte dentro de una copa. La sombra de otra hoja no es negra: lo
// que atraviesa y rebota en las de fuera sigue hacia dentro y se apaga con lo
// hondo que se esta (los metros de copa que hay hasta el sol, que los dice el
// mapa de sombras). 1 = en la superficie, 0 = muy dentro, o tapado por algo que
// no es la copa (una casa, un monte: estan a muchos metros).
float crownLight(vec3 world_position) {
    float view_depth = -(camera.view * vec4(world_position, 1.0)).z;
    vec2 turn = vogelTurn(3.917);
    const int kTaps = 4;
    const float kPerMeter = 0.9;
    const float kSpread = 0.45;  // metros alrededor
    for (int cascade = 0; cascade < kShadowCascadeCount; ++cascade) {
        if (view_depth >= shadows.split_distances[cascade]) continue;
        mat4 m = shadows.light_view_projection[cascade];
        vec3 ndc = (m * vec4(world_position, 1.0)).xyz;
        if (any(greaterThan(abs(ndc.xy), vec2(0.98))) || ndc.z > 1.0) continue;
        float per_meter = max(length(vec3(m[0][2], m[1][2], m[2][2])), 1e-6);
        float spread = kSpread / max(shadows.texel_world_sizes[cascade] * shadows.params.x, 1e-6);
        float light = 0.0;
        for (int i = 0; i < kTaps; ++i) {
            vec2 uv = ndc.xy * 0.5 + 0.5 + vogelPoint(i, turn) * (0.5 * spread);
            float above = max(ndc.z - textureLod(shadow_depth, vec3(uv, float(cascade)), 0.0).r, 0.0) / per_meter;
            light += exp(-kPerMeter * above);
        }
        return light / float(kTaps);
    }
    int levels = int(shadows.far_params.x + 0.5);
    for (int level = 0; level < levels; ++level) {
        vec3 coord;
        float edge;
        if (!farShadowCoord(level, world_position, 0.0, coord, edge)) continue;
        mat4 m = shadows.far_view_projection[level];
        float per_meter = max(length(vec3(m[0][2], m[1][2], m[2][2])), 1e-6);
        // Un texel mide mas que una hoja: lo de fuera de la copa sale a menos de uno.
        float shell = shadows.far_texels[level];
        float spread = max(kSpread, shell) / max(shell * shadows.params.x, 1e-6);
        float light = 0.0;
        for (int i = 0; i < kTaps; ++i) {
            vec2 uv = coord.xy + vogelPoint(i, turn) * (0.5 * spread);
            float above = max(coord.z - textureLod(shadow_depth, vec3(uv, shadows.far_params.w), 0.0).r, 0.0) / per_meter;
            light += exp(-kPerMeter * max(above - shell, 0.0));
        }
        // Con texeles asi de grandes, o con la funda de la copa, la media copa
        // que mira al sol sale entera a cero metros: la media de su luz.
        return light / float(kTaps) * mix(1.0, 0.4, smoothstep(0.2, 0.45, shell));
    }
    return 0.0;
}
#endif

// -----------------------------------------------------------------------------
// Sombras de las luces locales
// -----------------------------------------------------------------------------

// Mismo desplazamiento por normal que las cascadas, pero el texel de una
// proyeccion en perspectiva crece con la distancia a la luz, asi que su
// tamano en el mundo llega ya multiplicado por ella.
//
// Mas el error del LOD de la camara: de lejos la camara dibuja una malla
// simplificada cuyas caras pueden quedar hasta `lod_error` por detras de las
// del mapa (que usa la malla fina, estable). Sin este margen la superficie se
// sombreaba a si misma a parches (cuadros negros que desaparecian al
// acercarse). Es como mucho ~1 pixel de pantalla: no despega la sombra.
vec3 localNormalOffset(vec3 world_position, vec3 normal, float n_dot_l, float texel_world) {
    float sin_theta = sqrt(clamp(1.0 - n_dot_l * n_dot_l, 0.0, 1.0));
    float lod_error = local_shadows.params.w * length(world_position - camera.position.xyz);
    return world_position + normal * (texel_world * (0.5 + 1.5 * sin_theta) + lod_error);
}

// Proyecta en el mapa de la luz y filtra. Fuera del frustum: iluminado.
float localShadowLookup(sampler2DArrayShadow map, float map_size, vec4 light_clip, float layer) {
    if (light_clip.w <= 0.0) {
        return 1.0;
    }

    vec3 projected = light_clip.xyz / light_clip.w;
    vec2 uv = projected.xy * 0.5 + 0.5;

    if (projected.z > 1.0 || projected.z < 0.0 ||
        any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        return 1.0;
    }

    return optimizedPcf(map, map_size, uv, projected.z, layer);
}

float spotShadow(int slot, float distance_to_light, vec3 world_position, vec3 normal,
                 float n_dot_l) {
    float texel_world = local_shadows.spot_params[slot].x * distance_to_light;
    vec3 offset_position = localNormalOffset(world_position, normal, n_dot_l, texel_world);

    vec4 light_clip = local_shadows.spot_view_projection[slot] * vec4(offset_position, 1.0);
    return localShadowLookup(spot_shadow_maps, local_shadows.params.x, light_clip, float(slot));
}

// Cubo de sombras resuelto a mano: se elige la cara por el eje dominante de la
// direccion luz -> punto, con el mismo orden que la CPU (+X, -X, +Y, -Y, +Z,
// -Z). Cada cara tiene algo mas de 90 grados de FOV, asi que el PCF de los
// pixeles junto a una arista no se sale del mapa.
float pointShadow(int slot, vec3 light_position, vec3 world_position, vec3 normal,
                  float n_dot_l) {
    // El texel de la cara crece con la distancia a lo largo de su eje.
    vec3 axis_distance = abs(world_position - light_position);
    float axial = max(axis_distance.x, max(axis_distance.y, axis_distance.z));
    float texel_world = local_shadows.point_params[slot].x * axial;
    vec3 offset_position = localNormalOffset(world_position, normal, n_dot_l, texel_world);

    vec3 direction = offset_position - light_position;
    vec3 magnitude = abs(direction);
    int face;
    if (magnitude.x >= magnitude.y && magnitude.x >= magnitude.z) {
        face = direction.x > 0.0 ? 0 : 1;
    } else if (magnitude.y >= magnitude.z) {
        face = direction.y > 0.0 ? 2 : 3;
    } else {
        face = direction.z > 0.0 ? 4 : 5;
    }

    int layer = slot * kPointShadowFaceCount + face;
    vec4 light_clip = local_shadows.point_view_projection[layer] * vec4(offset_position, 1.0);
    return localShadowLookup(point_shadow_maps, local_shadows.params.y, light_clip, float(layer));
}

// Hueco de sombra guardado como float en el uniform buffer; -1 = sin sombra.
int shadowSlot(float encoded) {
    return int(floor(encoded + 0.5));
}

// Hash de una celda 3D a [0, 1).
float hash13(vec3 cell) {
    return fract(sin(dot(cell, vec3(12.9898, 78.233, 45.164))) * 43758.5453);
}

// --- Vision nocturna (efecto Purkinje) ---
// Con poca luz ven los bastones del ojo: no distinguen colores y son mas
// sensibles al azul-verde (507 nm). Se aplica SOLO a la luz de la luna y del
// cielo nocturno: lo que alumbra una farola o una antorcha lo ven los conos y
// conserva su color, este cerca o lejos de la luz y se mire donde se mire.
// (Hecho sobre la imagen final, lo iluminado de lejos por una farola quedaba
// gris al apartar la vista de la bombilla.)
// Luminancia escotopica de Larson et al. (XYZ), normalizada al blanco.
vec3 rodVision(vec3 linear_srgb) {
    float strength = lights.rt_shadows.y;
    if (strength <= 0.0) return linear_srgb;
    const mat3 kSrgbToXyz = mat3(0.4124, 0.2126, 0.0193, 0.3576, 0.7152, 0.1192, 0.1805, 0.0722, 0.9505);
    vec3 xyz = kSrgbToXyz * max(linear_srgb, vec3(0.0));
    float scotopic = xyz.x > 1e-7 ? max(xyz.y * (1.33 * (1.0 + (xyz.y + xyz.z) / xyz.x) - 1.68), 0.0) / 2.573 : xyz.y;
    // Gris azulado de los bastones (tinte de luminancia 1).
    const vec3 kRodTint = vec3(0.88, 1.01, 1.26);
    return mix(linear_srgb, scotopic * kRodTint, strength);
}

// --- Sombras por rayos de las luces locales ---
// Los 3x3 vecinos de la misma superficie (profundidad y normal parecidas) se
// leen una vez por pixel; cada luz promedia su visibilidad en los que la
// tienen. La mascara ya viene acumulada en el tiempo (rt_shadow_temporal.comp);
// esta media se lleva el poco ruido que queda sin que la sombra se corra a otra
// superficie.
uvec4 rt_neighbor_mask[9];
bool rt_neighbor_ok[9];

void loadRtShadowNeighborhood(float center_z, vec3 normal) {
#ifdef CRAMION_COMPAT
    for (int n = 0; n < 9; ++n) {
        rt_neighbor_mask[n] = uvec4(0u);
        rt_neighbor_ok[n] = false;
    }
#else
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 size = textureSize(rt_shadow_mask, 0);
    int n = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            ivec2 q = clamp(pixel + ivec2(dx, dy), ivec2(0), size - 1);
            rt_neighbor_mask[n] = texelFetch(rt_shadow_mask, q, 0);
            bool ok = true;
            if (dx != 0 || dy != 0) {
                float z = linearDepth(texelFetch(g_depth, q, 0).r);
                vec3 nq = decodeNormal(texelFetch(g_normal, q, 0).rg);
                ok = abs(z - center_z) <= center_z * 0.05 && dot(nq, normal) > 0.8;
            }
            rt_neighbor_ok[n] = ok;
            ++n;
        }
    }
#endif
}

// El sol en la mascara de rt_shadows.comp (despues de las 32 + 8 locales).
const int kRtSunId = kMaxPointLights + kMaxSpotLights;

// Visibilidad (0..1) de la luz `id` (puntuales 0..31, focos 32..39, sol 40),
// o -1 si no es de las 4 que el pase trazo en este pixel.
float rtLocalShadow(int id) {
    uint key = uint(id + 1);
    uvec4 own = rt_neighbor_mask[4] >> 10u;
    if (own.x != key && own.y != key && own.z != key && own.w != key) {
        return -1.0;
    }
    float sum = 0.0;
    float count = 0.0;
    for (int n = 0; n < 9; ++n) {
        if (!rt_neighbor_ok[n]) continue;
        uvec4 m = rt_neighbor_mask[n];
        for (int c = 0; c < 4; ++c) {
            if ((m[c] >> 10u) == key) {
                sum += float(m[c] & 1023u) / 1023.0;
                count += 1.0;
            }
        }
    }
    return count > 0.0 ? sum / count : -1.0;
}

// Ruido de valor 3D suave (Via Lactea, relieve de la luna).
float valueNoise(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash13(i), n100 = hash13(i + vec3(1, 0, 0));
    float n010 = hash13(i + vec3(0, 1, 0)), n110 = hash13(i + vec3(1, 1, 0));
    float n001 = hash13(i + vec3(0, 0, 1)), n101 = hash13(i + vec3(1, 0, 1));
    float n011 = hash13(i + vec3(0, 1, 1)), n111 = hash13(i + vec3(1, 1, 1));
    return mix(mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y),
               mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y), f.z);
}

float fbm(vec3 p) {
    float sum = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 5; ++i) {
        sum += valueNoise(p) * amplitude;
        p = p * 2.03 + vec3(17.1, 3.7, 9.2);
        amplitude *= 0.5;
    }
    return sum;
}

// Estrellas: la esfera del cielo se parte en una rejilla y solo unas pocas
// celdas tienen estrella. Dos capas: pocas brillantes y muchas tenues (como
// las magnitudes reales: por cada estrella brillante hay decenas debiles), con
// el color de su temperatura (azuladas, blancas, amarillas, anaranjadas).
// Van fijas a la direccion, asi que no se mueven al desplazarse la camara.
vec3 starLayer(vec3 view_direction, float density, float chance_min, float strength) {
    vec3 grid = view_direction * density;
    vec3 cell = floor(grid);
    float chance = hash13(cell);
    if (chance < chance_min) return vec3(0.0);
    // Posicion dentro de la celda (no todas en el centro).
    vec3 center = cell + 0.25 + 0.5 * vec3(hash13(cell + 7.1), hash13(cell + 3.3), hash13(cell + 5.7));
    float falloff = (1.0 - smoothstep(0.0, 0.32, length(grid - center)));
    float magnitude = (chance - chance_min) / (1.0 - chance_min);
    float brightness = magnitude * magnitude * magnitude * strength;
    float temperature = hash13(cell + 11.0);
    vec3 tint = temperature < 0.25 ? vec3(0.75, 0.85, 1.0)
              : temperature < 0.75 ? vec3(1.0, 0.98, 0.95)
              : temperature < 0.92 ? vec3(1.0, 0.88, 0.70)
                                   : vec3(1.0, 0.72, 0.50);
    return tint * falloff * brightness;
}

vec3 starField(vec3 view_direction) {
    return starLayer(view_direction, 170.0, 0.985, 1.6) + starLayer(view_direction, 420.0, 0.97, 0.35);
}

// Via Lactea: una banda tenue a lo largo de un circulo maximo inclinado, con
// nubes de polvo oscuro (ruido) y el nucleo mas brillante hacia un lado.
vec3 milkyWay(vec3 view_direction) {
    const vec3 kGalacticPole = normalize(vec3(0.35, 0.55, -0.76));
    float band = 1.0 - abs(dot(view_direction, kGalacticPole));
    band = pow(clamp(band, 0.0, 1.0), 14.0);
    if (band < 0.002) return vec3(0.0);
    float clouds = fbm(view_direction * 7.0);
    float dust = smoothstep(0.35, 0.75, fbm(view_direction * 13.0 + 4.0));
    const vec3 kCore = normalize(vec3(-0.7, 0.35, 0.62));
    float core = 0.6 + 0.9 * pow(max(dot(view_direction, kCore), 0.0), 3.0);
    return vec3(0.85, 0.88, 1.0) * band * clouds * (1.0 - 0.75 * dust) * core * 0.035;
}

// Luna: disco con los mares oscuros (ruido sobre su superficie), el borde un
// poco mas oscuro y un halo suave alrededor (la luz dispersada en el aire).
vec3 moonDisk(vec3 view_direction, vec3 to_moon) {
    float moon_cos = dot(view_direction, to_moon);
    const float kMoonCos = 0.99955;  // radio aparente ~1.7 grados (un poco mayor que el real: se lee mejor)
    vec3 color = vec3(0.0);
    if (moon_cos > kMoonCos - 0.0002) {
        // Coordenadas sobre el disco para el relieve.
        vec3 side = normalize(cross(to_moon, vec3(0.0, 1.0, 0.0) + vec3(1e-4)));
        vec3 up = cross(side, to_moon);
        vec2 disk = vec2(dot(view_direction, side), dot(view_direction, up)) / sqrt(1.0 - kMoonCos * kMoonCos);
        float r2 = dot(disk, disk);
        float mare = smoothstep(0.45, 0.62, fbm(vec3(disk * 2.2, 3.0)));
        float craters = fbm(vec3(disk * 9.0, 7.0));
        float albedo = mix(1.0, 0.55, mare) * (0.85 + 0.3 * craters);
        float limb = sqrt(max(1.0 - r2, 0.0));
        float edge = smoothstep(kMoonCos - 0.0002, kMoonCos + 0.0001, moon_cos);
        color += vec3(0.92, 0.94, 1.0) * albedo * (0.55 + 0.45 * limb) * edge * 0.9;
    }
    // Halo (aureola de la bruma).
    color += vec3(0.05, 0.06, 0.09) * pow(max(moon_cos, 0.0), 400.0);
    color += vec3(0.015, 0.02, 0.035) * pow(max(moon_cos, 0.0), 30.0);
    return color;
}

// Coordenadas de una direccion en la LUT del cielo (ver sky_lut.frag).
vec2 skyLutUv(vec3 direction) {
    // atan(0, 0) no esta definido (algun driver da NaN): mirando justo arriba
    // o abajo el acimut no importa.
    float azimuth = abs(direction.x) + abs(direction.z) > 1e-7 ? atan(direction.z, direction.x) : 0.0;
    float elevation = asin(clamp(direction.y, -1.0, 1.0));
    float v = 0.5 + 0.5 * sign(elevation) * sqrt(abs(elevation) / (0.5 * kPi));
    return vec2(azimuth / (2.0 * kPi) + 0.5, v);
}

// La LUT da la vuelta en u (acimut -pi..pi), pero su muestreador recorta al
// borde: a menos de medio texel del corte se mezclan a mano el ultimo y el
// primer texel (si no, una linea vertical en el halo del sol hacia -X).
vec3 skyLutFetch(vec2 uv) {
    float width = float(textureSize(sky_lut, 0).x);
    float x = uv.x * width - 0.5;
    if (x < 0.0 || x > width - 1.0) {
        float t = x < 0.0 ? x + 1.0 : x - (width - 1.0);  // 0 = ultimo texel, 1 = primero
        vec3 last = textureLod(sky_lut, vec2((width - 0.5) / width, uv.y), 0.0).rgb;
        vec3 first = textureLod(sky_lut, vec2(0.5 / width, uv.y), 0.0).rgb;
        return mix(last, first, clamp(t, 0.0, 1.0));
    }
    return textureLod(sky_lut, uv, 0.0).rgb;
}

vec3 skyRadiance(vec3 direction) {
    return skyLutFetch(skyLutUv(direction));
}

// Cielo con ciclo dia/noche. El color de fondo (azul, horizonte blanquecino,
// halo del sol, naranja del ocaso) sale de la dispersion atmosferica.
//
// `celestial` pinta los discos de sol y luna y las estrellas. La niebla y los
// reflejos lo desactivan: pintan el cielo "detras" del terreno y ahi no deben
// aparecer.
vec3 skyColor(vec3 view_direction, bool celestial) {
    // Cielo fotografiado: la foto ya trae el sol, las nubes y el horizonte.
    // Para la niebla (sin astros) un mip borroso: el color del aire, no el
    // detalle de la foto.
    if (lights.environment.x > 0.5) {
#ifdef CRAMION_COMPAT
        return textureLod(environment_map, view_direction, celestial ? 0.0 : 5.0).rgb;
#else
        float azimuth = abs(view_direction.x) + abs(view_direction.z) > 1e-7
                            ? atan(view_direction.z, view_direction.x)
                            : 0.0;
        vec2 uv = vec2(azimuth / (2.0 * kPi) + 0.5,
                       acos(clamp(view_direction.y, -1.0, 1.0)) / kPi);
        return textureLod(environment_hdr, uv, celestial ? 0.0 : 5.0).rgb;
#endif
    }

    vec3 to_sun = lights.sky_sun.xyz;
    vec3 to_moon = lights.sky_moon.xyz;
    float daylight = lights.sky_sun.w;
    float night = 1.0 - daylight;

    // Bajo el horizonte la atmosfera choca enseguida con el planeta y la LUT
    // es casi negra: ahi se ve la bruma del horizonte, que se apaga poco a
    // poco hacia el suelo (como un mar o una llanura lejana).
    // Con el degradado del Sky (sky_tint.w) la LUT ya trae el color del suelo:
    // se usa tal cual en la parte que manda el degradado.
    vec3 sky = skyRadiance(view_direction);
    if (view_direction.y < 0.0) {
        vec3 horizon = skyRadiance(normalize(vec3(view_direction.x, 0.0, view_direction.z)));
        vec3 faded = horizon * mix(0.85, 0.2, smoothstep(0.0, 0.15, -view_direction.y));
        // Desde lo alto, lo de abajo queda a kilometros y se funde con el
        // horizonte: la misma cuenta que el mar (water.frag), que se acaba antes.
        float down = max(camera.position.y - lights.fog_range.w, 0.0) / max(-view_direction.y, 1.0e-4);
        faded = mix(horizon, faded, exp(-down * 0.00012));
        sky = mix(faded, sky, clamp(lights.sky_tint.w, 0.0, 1.0));
    }

    // Brillo de fondo minimo de la noche (luz de estrellas y airglow).
    float height = clamp(view_direction.y * 0.5 + 0.5, 0.0, 1.0);
    sky += mix(vec3(0.010, 0.016, 0.035), vec3(0.002, 0.004, 0.012), height) * night;

    if (celestial) {
        // --- Disco solar con oscurecimiento del limbo ---
        float sun_cos = dot(view_direction, to_sun);
        float sun_visible = smoothstep(-0.02, 0.02, to_sun.y);
        // Un grado de ancho: el doble del real (0,53), lo que engorda en una foto.
        // Con tres grados era una bola enorme. (El coseno de angulos tan pequenos
        // se queda sin decimales: se mide con el seno.)
        float sun_sin = length(cross(view_direction, to_sun));
        float disk = sun_cos > 0.0 ? 1.0 - smoothstep(kSunDiskSin * 0.86, kSunDiskSin * 1.05, sun_sin) : 0.0;
        float limb = sqrt(clamp(1.0 - sun_sin * sun_sin / (kSunDiskSin * kSunDiskSin), 0.0, 1.0));
        vec3 sun_tint = mix(vec3(1.0, 0.35, 0.10), vec3(1.0, 0.96, 0.90),
                            smoothstep(0.0, 0.35, to_sun.y));
        sun_tint *= lights.sky_tint.rgb;  // tinte del sol del Sky (blanco = sin cambio)
        sky += sun_tint * disk * (0.4 + 0.6 * limb) * kSunDiskRadiance * kSunDiskBrighter * sun_visible;
        // El resplandor que lo rodea (el polvo del aire desvia un poco su luz): cae con
        // el cuadrado del angulo, y a diez grados ya no queda.
        if (sun_cos > 0.98) {
            float degrees_away = sun_sin * 57.29578;
            sky += sun_tint * (3.0 / (degrees_away * degrees_away + 0.3)) * (1.0 - smoothstep(4.0, 11.0, degrees_away)) * sun_visible;
        }

        // --- Luna, estrellas y Via Lactea ---
        // Cerca del horizonte las estrellas se apagan (mas aire delante).
        float moon_visible = smoothstep(-0.05, 0.05, to_moon.y) * night;
        float above_horizon = smoothstep(0.0, 0.25, view_direction.y);
        vec3 stars = starField(view_direction) * 0.5 + milkyWay(view_direction);
        // La luna tapa las estrellas que tiene detras.
        float behind_moon = smoothstep(0.99945, 0.99955, dot(view_direction, to_moon)) * moon_visible;
        sky += stars * night * night * above_horizon * (1.0 - behind_moon);
        sky += moonDisk(view_direction, to_moon) * moon_visible;
    }

    return sky;
}

// AO con rebote multiple (Jimenez et al., GTAO): en superficies claras la luz
// rebota dentro de los huecos, asi que la oclusion oscurece menos que en las
// oscuras. Evita que la nieve y la piedra clara queden sucias en las esquinas.
vec3 multiBounceAo(float ao, vec3 albedo) {
    vec3 a = 2.0404 * albedo - 0.3324;
    vec3 b = -4.7951 * albedo + 0.6417;
    vec3 c = 2.7552 * albedo + 0.6903;
    return max(vec3(ao), ((ao * a + b) * ao + c) * ao);
}


// SSAO desenfocado: media de la ventana de 4x4 pixeles (la que cubre las 16
// rotaciones del patron de ssao.frag). Solo se mezclan vecinos de la misma
// superficie: normal parecida y profundidad parecida.
//
// La tolerancia de profundidad es relativa (10%): con una absoluta, en suelos
// vistos de refilon los vecinos de la propia superficie ya diferian lo
// bastante para descartarse, la media quedaba incompleta y el patron 4x4 se
// veia como ruido dentro de las sombras.
float blurredSsao(vec3 normal) {
    ivec2 size = textureSize(ssao_map, 0);
    ivec2 center = ivec2(gl_FragCoord.xy);
    float center_depth = texelFetch(ssao_map, center, 0).g;
    float tolerance = center_depth * 0.10 + 0.05;

    // La ventana de 4x4 se desplaza para quedar dentro de la imagen (no se
    // recorta): asi siempre cubre las 16 rotaciones. Recortando, la ultima fila
    // y la ultima columna repetian vecinos y les faltaban rotaciones: una linea
    // de rayas oscuras en el borde de la imagen.
    ivec2 origin = clamp(center - ivec2(2), ivec2(0), max(size - ivec2(4), ivec2(0)));
    float sum = 0.0;
    float weight_sum = 0.0;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            ivec2 p = min(origin + ivec2(x, y), size - 1);
            vec2 s = texelFetch(ssao_map, p, 0).rg;
            vec3 n = decodeNormal(texelFetch(g_normal, p, 0).rg);
            float w = (abs(s.g - center_depth) < tolerance && dot(n, normal) > 0.8) ? 1.0 : 0.0;
            sum += s.r * w;
            weight_sum += w;
        }
    }
    return weight_sum > 0.0 ? sum / weight_sum : 1.0;
}

// GTAO (gtao.frag, lights.counts.z = 2): la misma media de 4x4 que
// blurredSsao, y ademas la normal doblada (ba, en octaedro) con los mismos
// pesos. Sin vecinos validos, la normal del pixel.
float blurredGtao(vec3 normal, out vec3 bent) {
    ivec2 size = textureSize(ssao_map, 0);
    ivec2 center = ivec2(gl_FragCoord.xy);
    float center_depth = texelFetch(ssao_map, center, 0).g;
    float tolerance = center_depth * 0.10 + 0.05;
    ivec2 origin = clamp(center - ivec2(2), ivec2(0), max(size - ivec2(4), ivec2(0)));
    float sum = 0.0;
    float weight_sum = 0.0;
    vec3 bent_sum = vec3(0.0);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            ivec2 p = min(origin + ivec2(x, y), size - 1);
            vec4 s = texelFetch(ssao_map, p, 0);
            vec3 n = decodeNormal(texelFetch(g_normal, p, 0).rg);
            float w = (abs(s.g - center_depth) < tolerance && dot(n, normal) > 0.8) ? 1.0 : 0.0;
            sum += s.r * w;
            bent_sum += decodeNormal(s.ba) * w;
            weight_sum += w;
        }
    }
    float bent_length = length(bent_sum);
    bent = bent_length > 1e-3 ? bent_sum / bent_length : normal;
    // La normal doblada nunca por detras de la superficie.
    if (dot(bent, normal) < 0.0) bent = normal;
    return weight_sum > 0.0 ? sum / weight_sum : 1.0;
}

// Oclusion especular con la normal doblada (GTSO, Jimenez et al. 2016; cono
// contra cono, como la aproximacion de Unreal): el cono visible (alrededor de
// la normal doblada, con la apertura que da la AO: AO = 1 - cos^2) contra el
// lobulo especular (alrededor del reflejo, mas abierto cuanto mas rugoso).
// Donde no hay oclusion (AO ~1) no cambia nada: entra con la oclusion.
float coneConeIntersection(float arc0, float arc1, float angle) {
    float difference = abs(arc0 - arc1);
    float span = max(arc0 + arc1 - difference, 1e-4);
    return smoothstep(0.0, 1.0, 1.0 - clamp((angle - difference) / span, 0.0, 1.0));
}

float bentSpecularOcclusion(vec3 bent, vec3 reflected, float ao, float roughness) {
    float cos_visible = sqrt(clamp(1.0 - ao, 0.0, 1.0));
    float visible_arc = acos(cos_visible);
    float specular_arc = max(roughness, 0.1) * kPi * 0.5;
    float angle = acos(clamp(dot(bent, reflected), -1.0, 1.0));
    float overlap = coneConeIntersection(visible_arc, specular_arc, angle);
    // Lobulo mas ancho que lo visible: solo llega la parte que cabe.
    float ratio = clamp((1.0 - cos_visible) / max(1.0 - cos(specular_arc), 1e-4), 0.0, 1.0);
    float occlusion = overlap * ratio;
    return mix(1.0, occlusion, clamp((1.0 - ao) * 4.0, 0.0, 1.0));
}

// Normal geometrica (la de la cara del triangulo) reconstruida del depth
// buffer: se toma, en cada eje, el vecino mas cercano en profundidad para no
// mezclar dos objetos en los bordes.
//
// El desplazamiento anti-acne de las sombras tiene que hacerse con esta
// normal, no con la de sombreado: la de sombreado es suave (interpolada entre
// vertices) y ademas lleva el normal map, asi que en mallas facetadas no
// coincide con la cara real y cada triangulo acababa sombreandose a si mismo
// con su propio patron ("sombras triangulares").
vec3 geometricNormal(float depth, vec3 world_position, vec3 view_direction) {
    ivec2 size = textureSize(g_depth, 0);
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    // El arma en primera persona lleva la profundidad comprimida: de ella sale
    // una lamina pegada a la camara, no su forma, y el horizonte de los reflejos
    // dejaba el metal en negro.
    if (depth < uintBitsToFloat(camera.motion.w)) return vec3(0.0);
    float center_z = linearDepth(depth);

    vec3 axes[2];
    for (int axis = 0; axis < 2; ++axis) {
        ivec2 step_offset = axis == 0 ? ivec2(1, 0) : ivec2(0, 1);
        ivec2 forward = clamp(pixel + step_offset, ivec2(0), size - 1);
        ivec2 backward = clamp(pixel - step_offset, ivec2(0), size - 1);
        float depth_forward = texelFetch(g_depth, forward, 0).r;
        float depth_backward = texelFetch(g_depth, backward, 0).r;

        // En el borde de la imagen uno de los dos vecinos es el propio pixel
        // (recortado): tiene su misma profundidad y siempre ganaba, el eje
        // salia casi nulo y la normal, ruido. En la primera y la ultima fila
        // (y columna) quedaban pixeles sueltos en sombra: una linea de rayas
        // oscuras en el borde. Se usa el vecino que existe.
        //
        // En una arista (esquina de una pared, pared con suelo) el vecino mas
        // parecido en profundidad podia ser el de la OTRA cara: la normal
        // salia girada, el desplazamiento de la sombra iba hacia dentro y el
        // horizonte de los reflejos cortaba la luz. Una linea oscura de un
        // pixel en los bordes de las paredes (con el jitter del TAA/FSR, en
        // pixeles distintos cada frame: la acumulacion la dejaba fina y
        // fija). Con dos vecinos por lado se elige el lado PLANO: en una
        // cara plana el depth (z/w) es lineal en pantalla, asi que
        // 2 d(1) - d(2) = d(0); el lado que cruza la arista no lo cumple.
        ivec2 forward2 = clamp(pixel + 2 * step_offset, ivec2(0), size - 1);
        ivec2 backward2 = clamp(pixel - 2 * step_offset, ivec2(0), size - 1);
        bool use_forward;
        if (forward == pixel || backward == pixel) {
            use_forward = forward != pixel;
        } else if (forward2 != forward && backward2 != backward) {
            float error_forward = abs(2.0 * depth_forward - texelFetch(g_depth, forward2, 0).r - depth);
            float error_backward = abs(2.0 * depth_backward - texelFetch(g_depth, backward2, 0).r - depth);
            use_forward = error_forward <= error_backward;
        } else {
            use_forward = abs(linearDepth(depth_forward) - center_z) <= abs(linearDepth(depth_backward) - center_z);
        }
        ivec2 neighbor = use_forward ? forward : backward;
        float neighbor_depth = use_forward ? depth_forward : depth_backward;
        vec3 neighbor_position =
            worldFromDepth((vec2(neighbor) + 0.5) / vec2(size), neighbor_depth);
        axes[axis] = (neighbor_position - world_position) * (use_forward ? 1.0 : -1.0);
    }

    vec3 n = cross(axes[0], axes[1]);
    float n_length = length(n);
    if (n_length < 1e-10) {
        return vec3(0.0);  // Sin vecinos utiles: se usara la de sombreado.
    }
    n /= n_length;
    return dot(n, view_direction) < 0.0 ? -n : n;
}

// Direccion en la que hay que leer una sonda de reflexion (centro `center`)
// para el rayo que sale de `position` en la direccion `direction`. La sonda
// vio la escena desde su centro, no desde este punto: se busca donde choca el
// rayo con lo que la sonda ve y se lee en la direccion de ese punto visto
// desde el centro.
//
// La sonda guarda en el alfa la distancia a la superficie que ve en cada
// direccion, asi que es un "depth buffer" esferico: se avanza por el rayo
// (pasos que crecen con la distancia) hasta que un punto queda por detras de
// esa superficie, y el cruce se afina por biseccion. Solo cuenta el paso de
// "delante" a "detras": el tramo inicial que la sonda no ve (el punto que
// refleja puede estar tapado desde ella) no es un choque.
const int kProbeSteps = 24;
const int kProbeRefineSteps = 6;
const float kProbeFirstStep = 0.05;  // metros
const float kProbeMaxDistance = 150.0;

vec3 probeDirection(samplerCube probe, vec3 center, vec3 position, vec3 direction) {
    vec3 offset = position - center;
    float growth = pow(kProbeMaxDistance / kProbeFirstStep, 1.0 / float(kProbeSteps));

    float previous_t = 0.0;
    float t = kProbeFirstStep;
    bool seen_in_front = false;
    for (int i = 0; i < kProbeSteps; ++i) {
        vec3 p = offset + direction * t;
        float p_distance = length(p);
        float surface = textureLod(probe, p / max(p_distance, 0.0001), 0.0).a;
        // Margen: la superficie de la sonda tiene la resolucion de un texel.
        bool behind = p_distance > surface + 0.02 * surface + 0.03;
        if (behind && seen_in_front) {
            float low = previous_t;
            float high = t;
            for (int r = 0; r < kProbeRefineSteps; ++r) {
                float middle = 0.5 * (low + high);
                vec3 q = offset + direction * middle;
                float q_distance = length(q);
                float q_surface = textureLod(probe, q / max(q_distance, 0.0001), 0.0).a;
                if (q_distance > q_surface) {
                    high = middle;
                } else {
                    low = middle;
                }
            }
            return normalize(offset + direction * high);
        }
        seen_in_front = seen_in_front || !behind;
        previous_t = t;
        t *= growth;
    }
    // Sin choque: muy lejos (cielo), la direccion casi no cambia.
    return normalize(offset + direction * kProbeMaxDistance);
}

// --- Sondas de reflexion colocadas (placed_probes.glsl): fuera del modo
// compatible, el array de cubos (mezcla de 2 por pixel); en el modo
// compatible, la unica sonda del frame en el hueco de la sonda de la camara
// (alli no hay sonda de la camara ni texturas libres: 16 de 16).
#ifdef CRAMION_COMPAT
#define PLACED_PROBE_SINGLE reflection_probe_0
#else
#define PLACED_PROBE_ARRAY placed_probe_cubes
#endif
#include "placed_probes.glsl"

// GI a resolucion completa: interpola los texeles de media resolucion de la
// misma superficie (profundidad y normal parecidas), para no sangrar luz entre
// objetos.
vec4 upsampledGi(float center_depth, vec3 normal) {
    ivec2 half_size = textureSize(gi_map, 0);
    ivec2 base = ivec2(gl_FragCoord.xy) / 2;
    float tolerance = center_depth * 0.08 + 0.05;

    // Centro de este pixel en coordenadas de texel de media resolucion: cada
    // texel pesa segun lo cerca que este (filtro en tienda). Con pesos iguales
    // en la ventana 4x4, un texel mas brillante se veia como un cuadrado.
    //
    // El texel h de media resolucion representa al pixel completo 2h (ver
    // ssgi.frag / rt_gi.comp), de centro 2h + 0.5: h = (frag - 0.5) / 2. Con
    // "- 0.5" el filtro quedaba desplazado un cuarto de texel y la GI se
    // corria hacia arriba a la izquierda.
    vec2 center = gl_FragCoord.xy * 0.5 - 0.25;

    vec4 sum = vec4(0.0);
    float weight_sum = 0.0;
#ifndef CRAMION_COMPAT
    // Interpolacion bilineal con los que son de su superficie: el pixel par es
    // su propio texel y el impar tiene uno a cada lado (la GI ya viene filtrada:
    // la ventana de 16 no la hacia mas suave y era un quinto de la iluminacion).
    // Solo los detalles de un pixel se quedan sin ninguno.
    vec2 f = center - vec2(base);
    for (int i = 0; i < 4; ++i) {
        ivec2 o = ivec2(i & 1, i >> 1);
        vec2 side = mix(1.0 - f, f, vec2(o));
        ivec2 p = min(base + o, half_size - 1);
        uvec4 surface = texelFetch(gi_guide, p, 0);
        float w = (abs(guideDepth(surface) - center_depth) < tolerance ? 1.0 : 0.0) *
                  max(dot(guideNormal(surface), normal), 0.0) * side.x * side.y;
        sum += texelFetch(gi_map, p, 0) * w;
        weight_sum += w;
    }
    if (weight_sum > 0.05) return sum / weight_sum;

    // Ninguno: de la ventana 4x4, el de profundidad mas parecida, si es de su
    // superficie. (De la profundidad basta la mitad de arriba del float.)
    ivec2 best = ivec2(-1);
    float least = tolerance;
    const ivec2 kGather[4] = ivec2[](ivec2(-1, 0), ivec2(0, 0), ivec2(0, -1), ivec2(-1, -1));
    for (int i = 0; i < 4; ++i) {
        ivec2 corner = base + ivec2(i & 1, i >> 1) * 2;
        uvec4 high = textureGather(gi_guide, vec2(corner) / vec2(half_size), 1);
        vec4 apart = abs(uintBitsToFloat((high << 16) | 0x8000u) - center_depth);
        for (int k = 0; k < 4; ++k) {
            if (apart[k] < least) {
                least = apart[k];
                best = corner + kGather[k];
            }
        }
    }
    if (best.x >= 0) {
        best = min(best, half_size - 1);
        if (dot(guideNormal(texelFetch(gi_guide, best, 0)), normal) > 0.0) return texelFetch(gi_map, best, 0);
    }
#else
    ivec2 full_size = textureSize(g_depth, 0);
    // center vale base o base + 0.5: la tienda (radio 2) solo tiene peso en
    // base - 1 .. base + 2. La ventana antigua (-2..1) cortaba la tienda por
    // un lado en los pixeles impares.
    for (int y = -1; y <= 2; ++y) {
        for (int x = -1; x <= 2; ++x) {
            // La tienda primero: en los pixeles pares la fila o columna +2
            // pesa 0 (hasta 7 de las 16 lecturas no servian para nada).
            vec2 offset = abs(vec2(base + ivec2(x, y)) - center);
            float tent = max(1.0 - offset.x * 0.5, 0.0) * max(1.0 - offset.y * 0.5, 0.0);
            if (tent <= 0.0) continue;
            ivec2 p = clamp(base + ivec2(x, y), ivec2(0), half_size - 1);
            ivec2 source = min(p * 2, full_size - 1);
            float depth = linearDepth(texelFetch(g_depth, source, 0).r);
            vec3 n = decodeNormal(texelFetch(g_normal, source, 0).rg);
            float w = (abs(depth - center_depth) < tolerance ? 1.0 : 0.0) *
                      max(dot(n, normal), 0.0) * tent;
            sum += texelFetch(gi_map, p, 0) * w;
            weight_sum += w;
        }
    }
    if (weight_sum > 0.001) return sum / weight_sum;
#endif
    // Sin vecinos de la misma superficie (siluetas de un pixel): sin rebote y
    // cielo entero. No el texel mas cercano: en una silueta ese texel es de
    // OTRO objeto (una pared en sombra, un interior) con visibilidad de cielo
    // casi 0, y los bordes se quedaban negros.
    return vec4(0.0, 0.0, 0.0, 1.0);
}

// Perspectiva aerea (Luz fisica del post-procesado): aerialTransmittance y
// aerialSkyDirection.
#include "aerial_perspective.glsl"

// Niebla exponencial por altura integrada a lo largo del rayo camara -> punto.
float heightFog(float distance_to_point, vec3 ray_direction) {
    // Densidad y caida del post-procesado (0.0018 y 0.08 por defecto).
    // Forma estable: c * (e^a0 - e^a1) / b, con a0 y a1 los exponentes de la
    // densidad en la camara y en el punto, escrita como
    // c * e^amax * (1 - e^(amin - amax)) / |b| (solo e^amax acotado: acotar
    // los dos dejaba la diferencia en 0 y sin niebla con la camara muy por
    // debajo de la base mirando abajo).
    // Antes exp(-d * b) se desbordaba (camara alta mirando abajo, o muy
    // lejos) y con la densidad 0 (niebla apagada) o desbordada salia
    // 0 * inf = NaN: pixeles negros o niebla total.
    if (lights.clouds.y <= 0.0) return 0.0;
    // Solo el tramo [desde, hasta] del post-procesado (fog_range): se integra
    // desde el punto del rayo a `desde` metros, como si la camara estuviera ahi.
    // Con el volumen del aire, lo de cerca ya va en el: solo lo de mas alla.
    float from = lights.air_volume.z > 0.5 ? max(lights.fog_range.x, lights.air_volume.x) : lights.fog_range.x;
    float t0 = clamp(from, 0.0, distance_to_point);
    float t1 = min(distance_to_point, max(lights.fog_range.y, t0));
    float span = t1 - t0;
    if (span <= 0.0) return 0.0;
    float falloff = lights.clouds.z > 0.0 ? lights.clouds.z : kFogHeightFalloff;
    float b = falloff * ray_direction.y;
    float a0 = -(camera.position.y + ray_direction.y * t0 - lights.fog_range.w) * falloff;
    float a1 = a0 - b * span;
    float a_max = max(a0, a1);
    float optical = abs(b) > 0.0001
        ? lights.clouds.y * exp(min(a_max, 80.0)) * (1.0 - exp(min(a0, a1) - a_max)) / abs(b)
        : lights.clouds.y * exp(min(a0, 80.0)) * span;
    return clamp(1.0 - exp(-max(optical, 0.0)), 0.0, 1.0);
}

// Compensacion de energia por dispersion multiple (Kulla-Conty; forma de
// Fdez-Aguera como en Filament/Unreal). GGX con un solo rebote pierde la luz
// que rebota varias veces entre microfacetas: en superficies rugosas (sobre
// todo metales) se veian mas oscuras de lo que son. La LUT de la BRDF da la
// energia que si refleja (A + B) y se devuelve el resto, tenido del color.
vec3 energyCompensation(vec2 brdf, vec3 f0) {
    return 1.0 + f0 * (1.0 / max(brdf.x + brdf.y, 0.001) - 1.0);
}

// Ruido de gradiente entrelazado (Jimenez 2014): desplaza el inicio de los
// rayos por pixel; el TAA lo promedia.
float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// Tamano del texel de las cascadas a esa distancia, CONTINUO: dentro de cada
// cascada va del texel de la anterior al suyo. Con el texel de la cascada
// elegida, el largo de las sombras de contacto saltaba en cada corte entre
// cascadas (una franja donde de pronto eran el doble de largas o
// desaparecian).
float continuousCascadeTexel(float view_depth) {
    float previous_split = 0.0;
    float previous_texel = shadows.texel_world_sizes[0];
    for (int i = 0; i < kShadowCascadeCount; ++i) {
        float split = shadows.split_distances[i];
        float texel = shadows.texel_world_sizes[i];
        if (view_depth < split || i == kShadowCascadeCount - 1) {
            float f = clamp((view_depth - previous_split) / max(split - previous_split, 1e-3), 0.0, 1.0);
            return mix(previous_texel, texel, f);
        }
        previous_split = split;
        previous_texel = texel;
    }
    return previous_texel;
}

// Sombras de contacto en pantalla (las "contact shadows" de Unreal/HDRP): un
// rayo corto hacia el sol marchado en ESPACIO DE VISTA sobre el depth buffer.
// Las cascadas no tienen detalle para las sombras pequenas (los pies en el
// suelo, piedras, huecos entre objetos). Solo para el sol, a menos de 60 m y
// si la cascada no lo ha oscurecido ya. Devuelve 1 = iluminado.
//
// Como la referencia (HDRP; h3r2tic, "depth buffer raymarching"):
//   - todo en profundidad lineal de vista: el sesgo es RELATIVO a la
//     profundidad (la precision del depth buffer cae con la distancia) mas
//     el tamano de un pixel (con abs: en Vulkan projection[1][1] es
//     negativo y sin abs salian sesgos negativos y todo negro);
//   - el rayo sale un poco separado de la superficie por su normal
//     geometrica (sin tocarse a si misma: nada de acne en cilindros);
//   - choque solo si el rayo se mete detras de lo que se ve MENOS que un
//     grosor (si no, lo que esta lejos detras de un objeto haria sombra);
//   - la sombra se suaviza con cuanto penetra el rayo y con la distancia
//     recorrida (penumbra); con el sol rasante se desvanece (ahi manda la
//     cascada).
// Recorrido EN PANTALLA, un depth por pixel (como las "screen space shadows"
// de Bend Studio en Days Gone): con pasos fijos en metros el rayo se saltaba
// lo fino (piernas, dedos) y el borde salia en escalones ("peine" alrededor de
// lo que toca el suelo) cuando no hay TAA, que es lo normal (Upscaler::Off).
// Pixel a pixel no quedan huecos: el borde es tan fino como la pantalla.
// La profundidad del rayo se interpola en 1/z (correcta en perspectiva) y el
// depth se lee con texelFetch: filtrado mezclaria el personaje con el fondo en
// su silueta y saldrian falsos choques (ruido alrededor del personaje).
// Con TAA (lights.environment.w >= 0) el inicio se desplaza con ruido
// distinto cada frame, que el TAA promedia; sin TAA, sin ruido.
//
// LARGO: solo lo que la cascada no resuelve (~10 texeles de su mapa, lo que
// abarca su PCF), no el largo entero del ajuste. El depth buffer solo tiene
// la cara que ve la camara: con un rayo de medio metro la sombra de todo el
// personaje salia de la pantalla, duplicaba la de la cascada con otra forma
// (escalones en el borde) y cambiaba al mover la camara (lo que hay detras
// del personaje se adivina con el grosor). Como Unreal/HDRP: la sombra de
// contacto es solo el ultimo tramo, pegado al suelo.
//
// DISTANCIA: se funden suave hasta lights.sky_map_depth.z (60 m por defecto,
// PostProcessSettings::contact_shadow_distance) y nunca mas alla de donde se
// desvanecen las cascadas (`max_distance`). Antes se cortaban de golpe a 60 m
// (un borde visible delante de la camara, justo donde acaba la luz
// volumetrica) y, si las cascadas acababan antes, quedaban solas: manchas
// negras sueltas sin la sombra grande que las explica.
float contactShadow(vec3 view_position, vec3 view_normal, vec3 view_to_light, float geometric_n_dot_l,
                    float cascade_texel, float max_distance) {
    float ray_length = lights.environment.z;
    float view_depth = -view_position.z;
    float fade_end = min(lights.sky_map_depth.z > 0.0 ? lights.sky_map_depth.z : 60.0, max_distance);
    float distance_fade = 1.0 - smoothstep(fade_end * 0.65, fade_end, view_depth);
    if (ray_length <= 0.0 || distance_fade <= 0.0) return 1.0;
    float grazing_fade = smoothstep(0.08, 0.3, geometric_n_dot_l) * distance_fade;
    if (grazing_fade <= 0.0) return 1.0;

    ray_length = min(ray_length, max(cascade_texel * 10.0, 0.05));
    ivec2 size = textureSize(g_depth, 0);
    // Tamano de un pixel en metros a esa distancia (projection[1][1] es
    // negativo en Vulkan: abs).
    float pixel_size = 2.0 * view_depth / (abs(camera.projection[1][1]) * float(size.y));
    vec3 origin = view_position + view_normal * max(pixel_size * 1.5, view_depth * 0.001);
    // Hacia la camara el rayo no puede cruzar el plano cercano.
    if (view_to_light.z > 0.0) {
        ray_length = min(ray_length, (-origin.z - 0.05) / view_to_light.z);
        if (ray_length <= pixel_size) return 1.0;
    }
    vec3 target = origin + view_to_light * ray_length;

    vec4 clip0 = camera.projection * vec4(origin, 1.0);
    vec4 clip1 = camera.projection * vec4(target, 1.0);
    vec2 pixel0 = (clip0.xy / clip0.w * 0.5 + 0.5) * vec2(size);
    vec2 pixel1 = (clip1.xy / clip1.w * 0.5 + 0.5) * vec2(size);
    float inv_depth0 = 1.0 / -origin.z;
    float inv_depth1 = 1.0 / -target.z;

    // Un paso por pixel (hasta 48; si el rayo es mas largo en pantalla se
    // estira el paso). Los primeros 1.5 pixeles son la propia superficie.
    float pixel_count = length(pixel1 - pixel0);
    if (pixel_count < 1.5) return 1.0;
    const int kMaxSteps = 48;
    int steps = int(min(ceil(pixel_count), float(kMaxSteps)));
    float ds = 1.0 / float(steps);
    float s0 = min(1.5 / pixel_count, 1.0);

    // El grosor supuesto de lo que tapa, y el sesgo: relativo a la
    // profundidad (precision del depth) + medio pixel de pendiente.
    // Lejos el sesgo crece con la profundidad: el grosor siempre le deja
    // margen (si no, la ventana [sesgo, grosor] quedaba en nada y salian
    // choques sueltos a manchas).
    float thickness = max(clamp(ray_length * 1.5, 0.05, 0.5), (view_depth * 0.003 + pixel_size) * 3.0);
    float frame = lights.environment.w;
    float jitter = frame >= 0.0 ? interleavedGradientNoise(gl_FragCoord.xy + 5.588238 * frame) : 0.0;

    float occlusion = 0.0;
    for (int i = 0; i < kMaxSteps; ++i) {
        if (i >= steps) break;
        float s = s0 + (float(i) + jitter) * ds * (1.0 - s0);
        if (s > 1.0) break;
        vec2 pixel = mix(pixel0, pixel1, s);
        ivec2 texel = ivec2(floor(pixel));
        if (any(lessThan(texel, ivec2(0))) || any(greaterThanEqual(texel, size))) break;
        float ray_depth = 1.0 / mix(inv_depth0, inv_depth1, s);
        float scene_depth = linearDepth(texelFetch(g_depth, texel, 0).r);
        float bias = scene_depth * 0.003 + pixel_size * (scene_depth / view_depth);
        // Cuanto esta el rayo por detras de lo que se ve.
        float penetration = ray_depth - scene_depth - bias;
        if (penetration > 0.0 && penetration < thickness) {
            // Fundido en el borde de la pantalla (ahi el rayo se queda sin
            // datos), en PIXELES: antes era el 5 % de la imagen (80-100 px) y
            // las sombras de contacto se borraban bastante antes del borde
            // de la vista.
            vec2 edge = min(pixel, vec2(size) - pixel);
            float edge_fade = clamp(min(edge.x, edge.y) / 16.0, 0.0, 1.0);
            // Entra suave (sin corte duro en el sesgo) y sale suave al
            // acercarse al grosor; lejos del origen, mas debil (penumbra).
            float soft = smoothstep(0.0, bias + pixel_size, penetration) *
                         (1.0 - smoothstep(0.5, 1.0, penetration / thickness));
            occlusion = max(occlusion, soft * (1.0 - s * s) * edge_fade);
            if (occlusion > 0.98) break;
        }
    }
    return 1.0 - occlusion * grazing_fade;
}

// Sistema de ambiente: niebla en el horizonte (dias de niebla, ventisca, arena)
// y el destello de un rayo en todo el cielo. `coverage` = cuanto tapa `color` (1
// el cielo; una nube, su opacidad).
vec3 weatherVeil(vec3 color, vec3 direction, float coverage) {
    if (lights.rt_shadows.w <= 0.0 && lights.rt_shadows.z <= 0.0) return color;
    vec3 haze = max(irradiance_sh.coefficients[0].rgb * 0.282095, vec3(0.0)) +
                vec3(0.75, 0.8, 1.0) * lights.rt_shadows.z * 0.25;
    float horizon = 1.0 - smoothstep(-0.05, 0.45, direction.y);
    color = mix(color, haze * coverage, clamp(lights.rt_shadows.w * mix(0.55, 1.0, horizon), 0.0, 1.0));
    return color + vec3(0.75, 0.8, 1.0) * lights.rt_shadows.z * (0.15 * coverage);
}

// El aire que hay delante de una nube a `mean` m (air_volume.glsl).
vec4 airBeforeCloud(vec3 direction, float mean) {
#ifndef CRAMION_COMPAT
    if (lights.environment.y > 0.5) {
        bool carries_fog = lights.air_volume.z > 0.5;
        float beyond = carries_fog && mean > lights.air_volume.x ? heightFog(mean, direction) : 0.0;
        vec4 air = airBefore(volumetric_map, v_uv, mean, lights.air_volume.x, lights.air_volume.y, beyond);
        return carries_fog ? airOverhead(air, direction.y, lights.fog_color.w) : air;
    }
#endif
    return vec4(0.0, 0.0, 0.0, 1.0);
}

// Las nubes delante de lo que se ve en este pixel, a `distance_to_point` m (el
// cielo, muy lejos). Su imagen no lleva el jitter del TAA: se descuenta.
// `sliding`: cuanto se corren en pantalla respecto a lo de detras (0..1, por su
// opacidad). Los vectores de movimiento son los de lo de detras: el TAA y los
// escaladores tienen que fiarse menos de la historia o dejan estela al volar.
vec3 throughClouds(vec3 color, float distance_to_point, out float sliding) {
    sliding = 0.0;
    if (lights.clouds.x < 0.5) return color;
    float mean;
    vec4 clouds = cloudLayer(clouds_map, v_uv - camera.jitter.xy * 0.5, distance_to_point, mean);
    float opacity = 1.0 - clouds.a;
    vec3 direction = normalize(worldFromDepth(v_uv, 0.5) - camera.position.xyz);
    if (!kMobile && opacity > 1.0e-3) {
        // Lo que lleva el cielo de al lado: la bruma del mal tiempo, el rayo y la
        // vision nocturna. Y el aire que hay delante de la nube.
        clouds.rgb = rodVision(weatherVeil(clouds.rgb, direction, opacity) / opacity) * opacity;
        vec4 air = airBeforeCloud(direction, mean);
        clouds.rgb = clouds.rgb * air.a + air.rgb * opacity;
    }
    if (camera.motion.z == 1u && clouds.a < 0.98) {
        vec4 cloud = camera.previous_view_projection * vec4(camera.position.xyz + direction * mean, 1.0);
        vec4 behind = camera.previous_view_projection *
                      vec4(camera.position.xyz + direction * min(distance_to_point, 1.0e6), 1.0);
        vec2 apart = cloud.w > 0.0 && behind.w > 0.0 ? cloud.xy / cloud.w - behind.xy / behind.w : vec2(1.0);
        sliding = (1.0 - clouds.a) * smoothstep(0.2, 2.0, length(apart * 0.5 * vec2(textureSize(g_depth, 0))));
    }
    return color * clouds.a + clouds.rgb;
}

// Iluminacion minima del movil en Baja (kMobile). Misma salida que main().
void mobileMain() {
    const ivec2 frag_pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(g_depth, frag_pixel, 0).r;
    vec3 world_position = worldFromDepth(v_uv, depth);
    vec3 color;
    float surface_distance = kProbeSkyDistance;
    if (depth >= 1.0) {
        // De dia sin astros (las estrellas son ruido fractal por pixel).
        color = skyColor(normalize(world_position - camera.position.xyz), lights.sky_sun.w < 0.98);
        float sliding;
        color = throughClouds(color, 1.0e9, sliding);
    } else {
        vec4 normal_sample = texelFetch(g_normal, frag_pixel, 0);
        vec4 albedo_sample = texelFetch(g_albedo, frag_pixel, 0);
        vec4 material_sample = texelFetch(g_material, frag_pixel, 0);
        vec3 normal = decodeNormal(normal_sample.rg);
        float roughness = clamp(normal_sample.b, 0.04, 1.0);
        float reflectance = normal_sample.a;
        vec3 emission = material_sample.rgb;
        float packed_a = material_sample.a < 0.0 ? -material_sample.a - 0.5 : material_sample.a;
        float self_shadow_level = floor(packed_a * 0.5);
        float metallic = clamp(packed_a - 2.0 * self_shadow_level, 0.0, 1.0);
        vec3 albedo = toLinear(albedo_sample.rgb);
        float ao = albedo_sample.a;

        vec3 to_camera = camera.position.xyz - world_position;
        float distance_to_camera = length(to_camera);
        vec3 view_direction = to_camera / max(distance_to_camera, 0.0001);
        float n_dot_v = max(dot(normal, view_direction), 0.0001);
        vec3 f0 = mix(vec3(reflectance), albedo, metallic);
        vec3 diffuse_albedo = albedo * (1.0 - metallic);

        // Ambiente: cielo (SH) y relleno nocturno, con la oclusion del G-buffer.
        vec3 night_fill = toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * (1.0 - lights.sky_sun.w) * 0.25;
        color = diffuse_albedo * (irradianceSh(normal) + night_fill) * ao;
        // Reflejo del entorno (una lectura) con la LUT de la BRDF.
        vec2 brdf = texture(brdf_lut, vec2(n_dot_v, roughness)).rg;
        vec3 reflected = reflect(-view_direction, normal);
        vec3 environment = textureLod(environment_map, reflected, roughness * kEnvironmentMaxLod).rgb;
        // Sondas de reflexion colocadas (en el movil, la unica del frame):
        // dentro de su caja, la habitacion en vez del cielo. Sin sondas
        // (placed_info.x = 0) no lee nada mas.
        vec4 placed = placedProbeReflection(world_position, reflected, roughness * kEnvironmentMaxLod);
        environment = environment * (1.0 - placed.a) + placed.rgb;
        color += environment * (f0 * brdf.x + brdf.y) * ao;

        // Sol: Lambert + Blinn-Phong normalizado.
        vec3 sun_radiance = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
        if (int(lights.sky_map_depth.w + 0.5) == 1) sun_radiance = vec3(0.0);  // sol horneado
        vec3 sun_direction = normalize(-lights.sun_direction_intensity.xyz);
        float sun_n_dot_l = dot(normal, sun_direction);
        if (sun_n_dot_l > 0.0 && dot(sun_radiance, sun_radiance) > 0.0) {
            float shadow = 1.0;
            if (shadows.params.y > 0.0) {
                int cascade_index = 0;
                shadow = mix(1.0, shadowFactor(world_position, normal, sun_n_dot_l, true, cascade_index), shadows.params.y);
            }
            shadow *= cloudShadow(world_position, sun_direction);
            vec3 h = normalize(sun_direction + view_direction);
            float alpha = roughness * roughness;
            float gloss = max(2.0 / max(alpha * alpha, 1e-4) - 2.0, 1.0);
            // Escala del motor: la BRDF por pi (disney_brdf.glsl: el difuso es albedo).
            float spec = pow(max(dot(normal, h), 0.0), gloss) * (gloss + 8.0) / 8.0;
            color += (diffuse_albedo + f0 * min(spec, 200.0)) * sun_radiance * (sun_n_dot_l * shadow);
        }

        // Luces puntuales (las de la tesela), sin sombras.
        int point_count = min(lights.counts.x, kMaxPointLights);
        uint point_mask = point_count >= 32 ? 0xFFFFFFFFu : (1u << uint(point_count)) - 1u;
        if (lights.light_tiles.z != 0u) {
            uvec2 tile = min(uvec2(gl_FragCoord.xy) / max(lights.light_tiles.xy, uvec2(1u)),
                             lights.light_tiles.zw - uvec2(1u));
            uint t = tile.y * lights.light_tiles.z + tile.x;
            point_mask &= lights.point_tiles[t >> 2u][t & 3u];
        }
        while (point_mask != 0u) {
            int i = findLSB(point_mask);
            point_mask &= point_mask - 1u;
            vec3 to_light = lights.points[i].position_range.xyz - world_position;
            float distance_to_light = length(to_light);
            if (distance_to_light > lights.points[i].position_range.w) continue;
            float n_dot_l = dot(normal, to_light) / max(distance_to_light, 0.0001);
            if (n_dot_l <= 0.0) continue;
            color += diffuse_albedo * lights.points[i].color_intensity.rgb * lights.points[i].color_intensity.a *
                     attenuation(distance_to_light, lights.points[i].position_range.w) * n_dot_l;
        }
        color = rodVision(color) + emission;

        vec3 ray_direction = -view_direction;
        vec3 fog_color = max(irradiance_sh.coefficients[0].rgb * 0.282095, vec3(0.0));
        float sun_alignment = max(dot(ray_direction, lights.sky_sun.xyz), 0.0);
        fog_color += toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w *
                     pow(sun_alignment, 10.0) * 0.35 * smoothstep(-0.05, 0.1, lights.sky_sun.y);
        fog_color += toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * 0.05;
        color = mix(color, fog_color * lights.fog_color.rgb, heightFog(distance_to_camera, ray_direction));
        surface_distance = distance_to_camera;
    }
    color = min(mix(color, vec3(0.0), isnan(color)), vec3(65504.0));
    out_color = vec4(color, camera.motion.z == 1u ? 0.0 : surface_distance);
}

// UNLIT: modo Unlit del juego (gama ultra baja; LightingPass::unlitPipeline, lighting_unlit.frag).
// El color del material con una luz minima, sin texturas extra ni bucles: el ambiente del cielo
// (armonicos del IBL, que se rehace 1 de cada 30 frames), Lambert del sol SIN sombras, la emision
// (la luz de las antorchas de los bloques ya viene ahi) y la niebla de altura. La oclusion del
// G-buffer (en los bloques: esquinas x luz del cielo por vertice) oscurece el ambiente y el sol:
// sin cascadas, eso es lo que deja oscuras las cuevas y los interiores. Sin sombras, SSAO, GI,
// reflejos, luces locales, nubes ni luz volumetrica. El cielo: la LUT sin astros (un degradado).
// Misma salida que main().
void unlitMain() {
    const ivec2 frag_pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(g_depth, frag_pixel, 0).r;
    vec3 world_position = worldFromDepth(v_uv, depth);
    vec3 color;
    float surface_distance = kProbeSkyDistance;
    if (depth >= 1.0) {
        color = skyColor(normalize(world_position - camera.position.xyz), false);
    } else {
        vec4 albedo_sample = texelFetch(g_albedo, frag_pixel, 0);
        vec3 normal = decodeNormal(texelFetch(g_normal, frag_pixel, 0).rg);
        vec3 emission = texelFetch(g_material, frag_pixel, 0).rgb;
        vec3 albedo = toLinear(albedo_sample.rgb);
        float ao = albedo_sample.a;

        vec3 night_fill = toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * (1.0 - lights.sky_sun.w) * 0.25;
        vec3 sun_radiance = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
        vec3 sun_direction = normalize(-lights.sun_direction_intensity.xyz);
        float sun_n_dot_l = max(dot(normal, sun_direction), 0.0);
        color = albedo * (irradianceSh(normal) + night_fill + sun_radiance * sun_n_dot_l) * ao + emission;

        vec3 to_camera = camera.position.xyz - world_position;
        float distance_to_camera = length(to_camera);
        vec3 ray_direction = -to_camera / max(distance_to_camera, 0.0001);
        vec3 fog_color = max(irradiance_sh.coefficients[0].rgb * 0.282095, vec3(0.0)) +
                         toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * 0.05;
        color = mix(color, fog_color * lights.fog_color.rgb, heightFog(distance_to_camera, ray_direction));
        surface_distance = distance_to_camera;
    }
    color = min(mix(color, vec3(0.0), isnan(color)), vec3(65504.0));
    out_color = vec4(color, camera.motion.z == 1u ? 0.0 : surface_distance);
}

#if defined(CRAMION_LIGHTING_PSX)
#define PSX_BINDING 33
#include "psx_common.glsl"

// Pipeline PSX (RenderPipeline::Psx; LightingPass::psxPipeline, lighting_psx.frag).
// La geometria ya trae la luz de su vertice: las luces locales sumadas a la
// emision y el coseno del sol donde iba la rugosidad (writeSurface). Aqui se
// junta con lo que es de toda la escena: el ambiente del cielo, el sol con su
// sombra, los lightmaps (en la emision) y la niebla. Sin especular, reflejos,
// GI ni oclusion de pantalla. Misma salida que main().
//
// La niebla es la recta de la consola, de `desde` a `hasta` metros. Del color
// del cielo en esa direccion, lo lejano se funde con lo que tiene detras y no
// se ve donde se acaba el mundo; con un color propio, tapa tambien el cielo.
void psxMain() {
    const ivec2 frag_pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(g_depth, frag_pixel, 0).r;
    float seen = depth;
#ifndef CRAMION_COMPAT
    // Orden sin Z-buffer: el bufer guarda huecos; la suya, en el modelo de
    // sombreado (gbuffer_surface.glsl).
    if (psx.depth.x > 0.0 && depth < 1.0) {
        uint stored = packUnorm4x8(texelFetch(g_shading, frag_pixel, 0));
        if (stored != 0u) seen = uintBitsToFloat(stored);
    }
#endif
    vec3 world_position = worldFromDepth(v_uv, seen);
    vec3 from_camera = world_position - camera.position.xyz;
    float distance_to_camera = length(from_camera);
    vec3 ray = from_camera / max(distance_to_camera, 0.0001);
    float sky_fog = clamp(psx.fog.w, 0.0, 1.0);
    vec3 fog_color = psx.fog_color.rgb;
    if (sky_fog > 0.0) fog_color = mix(fog_color, skyColor(normalize(vec3(ray.x, max(ray.y, 0.01), ray.z)), false), sky_fog);
    vec3 color;
    float surface_distance = kProbeSkyDistance;
    if (depth >= 1.0) {
        color = skyColor(ray, true);
        color = mix(color, fog_color, mix(psx.fog.z, smoothstep(0.0, -0.02, ray.y), sky_fog));
    } else {
        vec4 normal_sample = texelFetch(g_normal, frag_pixel, 0);
        vec4 albedo_sample = texelFetch(g_albedo, frag_pixel, 0);
        vec4 material_sample = texelFetch(g_material, frag_pixel, 0);
        vec3 normal = decodeNormal(normal_sample.rg);
        float sun_cosine = normal_sample.b;
        bool lightmapped = material_sample.a < 0.0;
        float packed_a = lightmapped ? -material_sample.a - 0.5 : material_sample.a;
        float sun_visible = 1.0 - floor(packed_a * 0.5) / 31.0;
        vec3 albedo = toLinear(albedo_sample.rgb);
        float ao = albedo_sample.a;

        // Con la luz horneada, el lightmap (en la emision) ya trae el cielo.
        vec3 night_fill = toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * (1.0 - lights.sky_sun.w) * 0.25;
        vec3 ambient = lightmapped && lights.probe_trust.z > 0.5 ? vec3(0.0) : max(irradianceSh(normal), vec3(0.0)) + night_fill;
        color = albedo * ambient * (ao * psx.fog_color.w);

        vec3 sun_radiance = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
        int baked_sun = int(lights.sky_map_depth.w + 0.5);
        if (baked_sun == 1 || (baked_sun == 2 && lightmapped)) sun_radiance = vec3(0.0);
        if (sun_cosine > 0.0 && dot(sun_radiance, sun_radiance) > 0.0) {
            float shadow = 1.0;
            if (psx.sun.w > 0.0 && shadows.params.y > 0.0) {
                int cascade_index = 0;
                shadow = mix(1.0, shadowFactor(world_position, normal, sun_cosine, true, cascade_index),
                             shadows.params.y * psx.sun.w);
            }
            color += albedo * sun_radiance * (sun_cosine * shadow * sun_visible * mix(0.6, 1.0, ao));
        }
        color += material_sample.rgb;

        float fog = clamp((distance_to_camera - psx.fog.x) / max(psx.fog.y - psx.fog.x, 0.001), 0.0, 1.0) * psx.fog.z;
        color = mix(color, fog_color, fog);
        surface_distance = distance_to_camera;
    }
    color = min(mix(color, vec3(0.0), isnan(color)), vec3(65504.0));
    out_color = vec4(color, camera.motion.z == 1u ? 0.0 : surface_distance);
}

// lighting_psx.frag: solo la iluminacion del pipeline PSX.
void main() {
    psxMain();
}
#elif defined(CRAMION_LIGHTING_UNLIT)
// lighting_unlit.frag: solo la iluminacion del modo Unlit (UNLIT).
void main() {
    unlitMain();
}
#elif defined(CRAMION_LIGHTING_MOBILE)
// lighting_mobile.frag: solo la iluminacion minima (el resto ni se compila).
void main() {
    mobileMain();
}
#else
// -----------------------------------------------------------------------------
// Luces por clusteres (las que no caben en las 32 puntuales y los 8 focos)
// -----------------------------------------------------------------------------
// Solo las del cluster del pixel. Sin sombras por rayos; el mapa de sombra si,
// si la luz tiene hueco. Usa surface_model.
vec3 clusterLighting(vec3 world_position, vec3 normal, vec3 geometric_normal, vec3 view_direction, vec3 albedo,
                     float roughness, float metallic, vec3 f0, vec3 energy, bool translucent,
                     float translucent_thickness, bool voxel_surface) {
    vec3 color = vec3(0.0);
    uvec2 cluster_range = clusterRange(gl_FragCoord.xy, world_position);
    for (uint k = 0u; k < cluster_range.y; ++k) {
        ClusterLight light = cluster_lights[cluster_items[cluster_range.x + k]];
        // Luz de bloque (puntual con direction_inner.w = 1) sobre un voxel.
        if (voxel_surface && light.params.x < -1.5 && light.params.x > -2.5 && light.direction_inner.w > 0.5) {
            continue;
        }
        vec3 light_direction;
        float distance_to_light;
        vec3 radiance;
        if (!clusterLightIncoming(light, world_position, light_direction, distance_to_light, radiance)) {
            continue;
        }
        bool from_behind = dot(normal, light_direction) <= 0.0;
        if (from_behind && !translucent) {
            continue;
        }
        vec3 shadow_position = from_behind ? world_position - geometric_normal * translucent_thickness : world_position;
        vec3 shadow_normal = from_behind ? -geometric_normal : geometric_normal;
        float light_shadow = 1.0;
        int slot = shadowSlot(light.params.y);
        if (slot >= 0 && local_shadows.params.z > 0.0) {
            float n_dot_shadow = max(dot(shadow_normal, light_direction), 0.0);
            if (light.params.x < -1.5) {
                light_shadow = pointShadow(slot, light.position_range.xyz, shadow_position, shadow_normal, n_dot_shadow);
                light_shadow = mix(1.0, light_shadow,
                                   local_shadows.params.z * local_shadows.point_params[slot].y * light.params.z);
            } else {
                light_shadow = spotShadow(slot, distance_to_light, shadow_position, shadow_normal, n_dot_shadow);
                light_shadow = mix(1.0, light_shadow, local_shadows.params.z * light.params.z);
            }
        }
        float light_size = light.params.w / max(distance_to_light, 0.01);
        color += (from_behind ? radiance * disneyTranslucency(surface_model, normal, view_direction,
                                                              light_direction, albedo, metallic)
                              : shade(light_direction, radiance, normal, view_direction, albedo, roughness,
                                      metallic, f0, energy, min(light_size, 1.0))) *
                 light_shadow;
    }
    return color;
}

// -----------------------------------------------------------------------------
// El aire entre la camara y una superficie
// -----------------------------------------------------------------------------
// `point_sky`: cuanto cielo ve el punto (0..1).
vec3 surfaceAir(vec3 color, vec3 ray_direction, float distance_to_camera, float point_sky) {
    // --- Niebla por altura hacia el color del cielo ---
    // Mirando hacia el sol la niebla se ilumina (dispersion hacia delante),
    // lo que da la sensacion de aire entre la camara y el horizonte.
    // El aire solo dispersa la luz que le llega: en un interior o una
    // calle estrecha no ve el cielo ni el sol, asi que su niebla es mucho
    // mas oscura (si no, todo queda velado de azul). Se aproxima con la
    // visibilidad del cielo del punto que se mira.
    // El color es la luz MEDIA del cielo (el termino constante de su
    // irradiancia), no el cielo de esa direccion: con el cielo la niebla
    // "reflejaba" el skybox (su degradado, las nubes, la luna) sobre las
    // paredes. Mas el halo hacia el sol y un minimo nocturno. Los
    // armonicos ya estan divididos por pi: c0 * Y00 es esa radiancia
    // media (dividir otra vez por pi oscurecia la niebla tres veces y el
    // horizonte quedaba como una franja gris oscura).
    vec3 fog_color = max(irradiance_sh.coefficients[0].rgb * 0.282095, vec3(0.0));
    float sun_alignment = max(dot(ray_direction, lights.sky_sun.xyz), 0.0);
    fog_color += toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w *
                 pow(sun_alignment, 10.0) * 0.35 * smoothstep(-0.05, 0.1, lights.sky_sun.y);
    // Pero solo para el aire cercano a la superficie: la visibilidad de la
    // GI de pantalla (gi.a) es la del PUNTO, no la del aire entre la camara
    // y el. En la niebla lejana sus huecos (siluetas, rayos que chocan con
    // el terreno de al lado, ruido de las 16 rotaciones) ponian el color de
    // la niebla casi a negro: manchas negras sobre la niebla con la GI
    // encendida. Con la distancia pesa cada vez menos: el aire lejano ve
    // el cielo.
    float air_sky = mix(point_sky, 1.0, smoothstep(6.0, 40.0, distance_to_camera));
    fog_color *= mix(0.08, 1.0, air_sky);
    fog_color += toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * 0.05;
    fog_color *= lights.fog_color.rgb;
#ifndef CRAMION_COMPAT
    // Con el volumen del aire esto es solo lo de mas alla: el mismo color que
    // tiene la ultima rebanada en esa direccion (sin costura).
    if (lights.air_volume.z > 0.5) fog_color = airFar(volumetric_map, v_uv);
#endif
    float fog = heightFog(distance_to_camera, ray_direction);
    color = mix(color, fog_color, fog);
    // --- Perspectiva aerea (Luz fisica; lights.fog_range.z, 0 = no) ---
    // El mismo aire a escala de kilometros: lo lejano pierde contraste y
    // se funde con el horizonte del cielo de esa direccion (azul de dia,
    // calido hacia el sol al atardecer). Con la visibilidad del cielo del
    // aire cercano, como la niebla (un interior no se vela de cielo).
    if (lights.fog_range.z > 0.0) {
        vec3 air = aerialTransmittance(camera.position.y, distance_to_camera, ray_direction,
                                       lights.fog_range.z);
        vec3 air_light = skyColor(aerialSkyDirection(ray_direction), false) * mix(0.08, 1.0, air_sky);
        color = color * air + air_light * (1.0 - air);
    }
    return color;
}

#ifndef CRAMION_COMPAT
// -----------------------------------------------------------------------------
// Path tracing en tiempo real (VulkanRenderer::pathTracingRealtimeActive)
// -----------------------------------------------------------------------------
// Toda la luz que sale de la superficie (sol, cielo, luces, rebotes, reflejos y
// emision) la trazo antes path_trace_common.glsl, un camino por pixel, y viene
// en ssr_map con su ruido: lo quita DLSS Ray Reconstruction al escalar. Aqui
// solo se anade lo que los rayos no ven: el destello de un rayo, el minimo de
// noche, las luces por clusteres, la vision nocturna y el aire.
vec3 tracedSurface(ivec2 pixel, float depth, vec3 world_position, out float surface_distance) {
    vec4 traced = texelFetch(ssr_map, pixel, 0);  // a = el camino vio el cielo
    vec4 normal_sample = texelFetch(g_normal, pixel, 0);
    vec4 albedo_sample = texelFetch(g_albedo, pixel, 0);
    vec4 material_sample = texelFetch(g_material, pixel, 0);
    vec3 normal = decodeNormal(normal_sample.rg);
    float roughness = clamp(normal_sample.b, 0.04, 1.0);
    float packed_a = material_sample.a < 0.0 ? -material_sample.a - 0.5 : material_sample.a;
    float metallic = packed_a - 2.0 * floor(packed_a * 0.5);
    vec3 albedo = toLinear(albedo_sample.rgb);
    surface_model = decodeShading(texelFetch(g_shading, pixel, 0), normal);

    vec3 to_camera = camera.position.xyz - world_position;
    surface_distance = length(to_camera);
    vec3 view_direction = to_camera / max(surface_distance, 0.0001);

    vec3 color = traced.rgb;
    if (surface_model.model == kShadingUnlit) {
        color = albedo + material_sample.rgb;
    } else {
        // Minimo de noche (luz de estrellas, rebotes lejanos) y destello de un rayo.
        vec3 fill = toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * (1.0 - lights.sky_sun.w) * 0.25 *
                    albedo_sample.a;
        fill += vec3(0.75, 0.8, 1.0) * lights.rt_shadows.z * (0.45 + 0.55 * max(normal.y, 0.0)) * traced.a;
        color += fill * albedo * (1.0 - metallic);
        // De noche, lo que alumbra poco lo ven los bastones; lo que alumbra una
        // luz de cerca conserva su color (aqui viene ya todo sumado: se decide
        // por lo claro que esta).
        if (lights.rt_shadows.y > 0.0) {
            float cones = smoothstep(0.03, 0.3, dot(color, vec3(0.2126, 0.7152, 0.0722)));
            color = mix(rodVision(color), color, cones);
        }
        if (clusterRange(gl_FragCoord.xy, world_position).y > 0u) {
            vec3 geometric_normal = geometricNormal(depth, world_position, view_direction);
            if (dot(geometric_normal, geometric_normal) < 0.5) geometric_normal = normal;
            bool translucent = shadingTranslucency(surface_model) > 0.0;
            float thickness = surface_model.model == kShadingGrass ? 0.01 : mix(0.01, 0.3, surface_model.params.z);
            vec3 f0 = disneyF0(surface_model, albedo, normal_sample.a, metallic);
            vec2 brdf = texture(brdf_lut, vec2(max(dot(normal, view_direction), 0.0001), roughness)).rg;
            color += clusterLighting(world_position, normal, geometric_normal, view_direction, albedo, roughness,
                                     metallic, f0, energyCompensation(brdf, f0), translucent, thickness, false);
        }
    }
    return surfaceAir(color, -view_direction, surface_distance, clamp(traced.a, 0.0, 1.0));
}
#endif

// Lo que refleja una superficie donde ni los rayos ni la pantalla lo saben: las
// sondas colocadas (con caja), la de la camara y el cielo. Donde las colocadas
// cubren del todo, ni la de la camara ni el cielo; en su fundido, se mezclan.
vec3 surroundingsReflection(vec3 world_position, vec3 reflected, float roughness, float sky_visibility) {
    float lod = roughness * kEnvironmentMaxLod;
    vec4 placed = placedProbeReflection(world_position, reflected, lod);
    vec3 light = vec3(0.0);
    if (placed.a < 0.999) {
        light = skyReflection(world_position, reflected, roughness) * sky_visibility;
        // Cada cubo con su peso: el del fundido por la confianza en el (la CPU la
        // baja si la camara se ha ido a donde ese cubo no ve: una sonda capturada
        // en otra habitacion no vale aqui).
        float weight_0 = lights.probes[0].w * lights.probe_trust.x;
        float weight_1 = 0.0;
#ifndef CRAMION_COMPAT
        weight_1 = lights.probes[1].w * lights.probe_trust.y;
#endif
        float probe_weight = weight_0 + weight_1;
        if (probe_weight > 0.001) {
            vec3 probe_light = vec3(0.0);
            if (weight_0 > 0.001) {
                vec3 d = probeDirection(reflection_probe_0, lights.probes[0].xyz, world_position, reflected);
                probe_light += textureLod(reflection_probe_0, d, lod).rgb * weight_0;
            }
#ifndef CRAMION_COMPAT
            if (weight_1 > 0.001) {
                vec3 d = probeDirection(reflection_probe_1, lights.probes[1].xyz, world_position, reflected);
                probe_light += textureLod(reflection_probe_1, d, lod).rgb * weight_1;
            }
#endif
            // La parte sin sonda de confianza se queda con el cielo.
            light = mix(light, probe_light / probe_weight, min(probe_weight, 1.0));
        }
    }
    return light * (1.0 - placed.a) + placed.rgb;
}

void main() {
    if (kMobile) {
        mobileMain();
        return;
    }
    // El G-buffer se lee por pixel (texelFetch): es del mismo tamano que esta
    // imagen, y con texture() el muestreador lineal mezclaba 4 texeles.
    const ivec2 frag_pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(g_depth, frag_pixel, 0).r;

    // El depth se limpia a 1.0: ese valor significa "aqui no hay geometria".
    vec3 world_position = worldFromDepth(v_uv, depth);
    vec3 color;
    // Distancia de la camara a lo que se ve: la guarda la captura de la sonda
    // de reflexion (en la imagen de pantalla no la lee nadie).
    float surface_distance = kProbeSkyDistance;
    // Luz reflejada (SSR o rayos) en superficies poco rugosas: se mueve con
    // lo reflejado, no con la superficie, asi que la reproyeccion del TAA, FSR
    // y DLSS la deja con estela. Va a la mascara reactiva (alfa de la salida).
    float reflection_luma = 0.0;
    float cloud_sliding = 0.0;  // lo mismo con las nubes al volar (throughClouds)

    if (depth >= 1.0) {
        // --- Cielo ---
        color = skyColor(normalize(world_position - camera.position.xyz), true);
        // (Las nubes, al final: llevan delante solo el aire que hay hasta ellas.)
        color = weatherVeil(color, normalize(world_position - camera.position.xyz), 1.0);
        // El cielo nocturno tambien lo ven los bastones.
        color = rodVision(color);
        // Vista Escena Unlit / Wireframe (shadows.params.z 2 / 3, con
        // exposicion 1): fondo liso.
        if (shadows.params.z > 1.5) {
            color = shadows.params.z > 2.5 ? vec3(0.03, 0.035, 0.045) : vec3(0.32, 0.38, 0.46);
        }
    }
#ifndef CRAMION_COMPAT
    else if (lights.rt_shadows.x > 7.5) {
        // Path tracing en tiempo real: la luz de la superficie ya viene trazada.
        color = tracedSurface(frag_pixel, depth, world_position, surface_distance);
    }
#endif
    else {
        vec4 normal_sample = texelFetch(g_normal, frag_pixel, 0);
        vec4 albedo_sample = texelFetch(g_albedo, frag_pixel, 0);

        vec3 normal = decodeNormal(normal_sample.rg);
        float roughness = clamp(normal_sample.b, 0.04, 1.0);
        // F0 de la parte no metalica (0.04 casi siempre; el marmol pulido, mas).
        float reflectance = normal_sample.a;
        vec4 material_sample = texelFetch(g_material, frag_pixel, 0);
        vec3 emission = material_sample.rgb;
        // Alfa = metalicidad + 2 x nivel de sombra del sol (32 niveles: la
        // propia del relieve por la horneada del lightmap); negativo = el pixel
        // lleva lightmap (gbuffer_surface.glsl).
        bool lightmapped = material_sample.a < 0.0;
        float packed_a = lightmapped ? -material_sample.a - 0.5 : material_sample.a;
        float self_shadow_level = floor(packed_a * 0.5);
        float metallic = packed_a - 2.0 * self_shadow_level;
        float relief_shadow = 1.0 - self_shadow_level / 31.0;
        // Los lightmaps llevan la luz rebotada, el cielo y las luces Horneadas
        // (Fase 3): ni el cielo ni la GI se suman otra vez.
        bool lm_irradiance = lightmapped && lights.probe_trust.z > 0.5;
        vec3 albedo = toLinear(albedo_sample.rgb);

        vec3 to_camera = camera.position.xyz - world_position;
        float distance_to_camera = length(to_camera);
        vec3 view_direction = to_camera / max(distance_to_camera, 0.0001);
        float n_dot_v = max(dot(normal, view_direction), 0.0001);
        float distance_to_camera_z = linearDepth(depth);

        // Normal de la cara real, para el desplazamiento de las sombras.
        vec3 geometric_normal = geometricNormal(depth, world_position, view_direction);
        if (dot(geometric_normal, geometric_normal) < 0.5) {
            geometric_normal = normal;
        }

        // AO horneada del material x SSAO (contactos). Con GTAO
        // (counts.z = 2) ademas la normal doblada: el cielo se mira por donde
        // llega la luz y el reflejo se ocluye con ella.
        vec3 bent_normal = normal;
        bool gtao = false;
        float ssao = 1.0;
        if (lights.counts.z == 1) {
            ssao = blurredSsao(normal);
        }
#ifndef CRAMION_COMPAT
        else if (lights.counts.z == 2) {
            ssao = blurredGtao(normal, bent_normal);
            gtao = true;
        } else if (lights.counts.z == 3) {
            // Con la GI por rayos, solo el contacto: a media resolucion y con su
            // filtro, la luz rebotada no llega a las grietas ni al borde de los pies
            // en el suelo (VulkanRenderer::contactOcclusionNow). El cielo que ve cada
            // punto ya lo dicen los rayos: sin normal doblada.
            vec3 unused;
            ssao = blurredGtao(normal, unused);
        }
#endif
        float ao = albedo_sample.a * ssao;

        vec3 sun_radiance = toLinear(lights.sun_color_ambient.rgb) *
                            lights.sun_direction_intensity.w;
        vec3 sun_direction = normalize(-lights.sun_direction_intensity.xyz);
        // De donde salen las sombras del sol (VulkanRenderer::sunShadowSource):
        // 1 = sol horneado entero en un .crbake antiguo (su luz directa y sus
        // sombras ya vienen en la GI horneada, gi.rgb); 2 = .crbake con
        // lightmaps: el sol en tiempo real y su sombra horneada (relief_shadow)
        // en lo que lleva lightmap.
        int sun_mode = int(lights.sky_map_depth.w + 0.5);
        bool sun_baked = sun_mode == 1;
        bool sun_from_lightmap = sun_mode == 2 && lightmapped;
        if (sun_baked) {
            sun_radiance = vec3(0.0);
        }

        // --- Ambiente: IBL del entorno (cielo + suelo) ---
        // Modelo de Disney de este pixel (y el tinte especular en F0).
#ifdef CRAMION_COMPAT
        surface_model = standardShading();
#else
        surface_model = decodeShading(texelFetch(g_shading, frag_pixel, 0), normal);
#endif
        vec3 f0 = disneyF0(surface_model, albedo, reflectance, metallic);
        // Subsurface y hierba: lo que atraviesa se mira en la cara de atras, a
        // este grosor (la brizna siempre es fina).
        bool translucent = shadingTranslucency(surface_model) > 0.0;
        float translucent_thickness = surface_model.model == kShadingGrass ? 0.01
                                                                           : mix(0.01, 0.3, surface_model.params.z);
        // Pixel de voxel (voxel.frag: estandar con b = a = 1). Las luces de
        // los bloques (PointLight::skip_voxels) no lo iluminan: ya lleva esa
        // luz propagada por celdas, que no atraviesa paredes (la puntual va
        // sin sombra). En el modo compatible no hay marca.
        bool voxel_surface = surface_model.model == kShadingStandard && surface_model.params.y > 0.99 &&
                             surface_model.params.z > 0.99;
        // Fresnel con rugosidad (Lagarde): en superficies rugosas el borde
        // brilla menos.
        vec3 env_fresnel = f0 + (max(vec3(1.0 - roughness), f0) - f0) * pow(1.0 - n_dot_v, 5.0);

        // GI: luz rebotada y cuanto cielo ve el punto a gran escala.
        vec4 gi = lights.counts.w != 0 ? upsampledGi(distance_to_camera_z, normal)
                                       : vec4(0.0, 0.0, 0.0, 1.0);
        // La visibilidad se suaviza un poco: el SSAO ya oscurece los contactos
        // cercanos y aplicar ambas enteras los oscureceria dos veces. Pero
        // poco: un suelo de 15% de cielo en todas partes llenaba los
        // interiores de una luz azul plana; ahi la luz es sobre todo la
        // rebotada (calida, de las zonas al sol).
        // La hierba, con la GI y la oclusion de pantalla, poco: ven sus propias
        // briznas como un muro alrededor de cada pixel y a la sombra salia casi
        // negra; lo que se tapan entre ellas ya va en su oclusion.
        bool screen_gi = lights.counts.w == 2;
        if (surface_model.model == kShadingGrass) {
            ssao = mix(1.0, ssao, 0.3);
            ao = albedo_sample.a * ssao;
            bent_normal = normal;
        }
        // Las hojas: lo que tapa su copa ya lo ven la GI (gi.a) y el mapa del
        // cielo. Con la oclusion de la copa y la de pantalla encima, el lado en
        // sombra de un abeto salia negro (el path tracing lo da verde). Sin GI,
        // la de la copa es la unica: se queda a medias.
        if (surface_model.model == kShadingSubsurface && shadingThickness(surface_model) < 0.2) {
            ao = lights.counts.w != 0 ? 1.0 : mix(1.0, ao, 0.4);
        }
        float sky_visibility = mix(1.0, gi.a, screen_gi && surface_model.model == kShadingGrass ? 0.35 : 0.95);
        // Sin rayos: lo que lo tapa por encima aunque no salga en pantalla
        // (copas, tejados, techos de bloques); se queda la mas oscura de las
        // dos. Los voxeles no: su luz del cielo ya va en la oclusion (por
        // celdas) y el mapa la contaria dos veces.
        // (El mapa nunca baja de 0.15: a lo que ya ve menos no le cambia nada.)
        if (!voxel_surface && sky_visibility > 0.15) {
            sky_visibility = min(sky_visibility, skyMapVisibility(world_position, normal));
        }

        // Difuso: irradiancia del cielo (armonicos esfericos) en la parte que
        // ve el cielo, mas la luz rebotada. Relleno minimo de noche (luz de
        // estrellas, rebotes lejanos) para no llegar al negro absoluto.
        // Cielo cubierto: las nubes reparten la luz del sol por todo el cielo,
        // asi que la luz ambiente pasa del azul del cielo despejado a un gris
        // neutro (algo mas clara), como en un dia nublado.
        vec3 sky_irradiance = irradianceSh(gtao ? bent_normal : normal);
        if (lights.clouds.x > 0.5 && lights.clouds.w > 0.0) {
            float overcast = lights.clouds.w * lights.clouds.w;
            float luminance_sky = dot(sky_irradiance, vec3(0.2126, 0.7152, 0.0722));
            sky_irradiance = mix(sky_irradiance, vec3(luminance_sky * 1.15), overcast * 0.85);
        }
        vec3 night_fill = toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a * (1.0 - lights.sky_sun.w) * 0.25;
        vec3 diffuse_light = lm_irradiance ? night_fill : sky_irradiance * sky_visibility + gi.rgb + night_fill;
        // Destello de un rayo (sistema de ambiente): luz blanca azulada de
        // todo el cielo, mas en lo que mira hacia arriba y ve el cielo.
        if (lights.rt_shadows.z > 0.0) {
            diffuse_light += vec3(0.75, 0.8, 1.0) * lights.rt_shadows.z * (0.45 + 0.55 * max(normal.y, 0.0)) *
                             sky_visibility;
        }
        vec3 diffuse_ibl = diffuse_light * albedo * (1.0 - env_fresnel) * (1.0 - metallic);
        // Hojas y demas subsurface: la luz del cielo que les llega por detras
        // tambien las atraviesa (contra el cielo, una copa no se ve negra).
        if (translucent && !lm_irradiance) {
            // (La rebotada, la misma por las dos caras: lo que traspasa es fino.)
            diffuse_ibl += (irradianceSh(-normal) * sky_visibility + gi.rgb) * translucencyColor(surface_model, albedo) *
                           shadingTranslucency(surface_model) * 0.5 * (1.0 - metallic);
        }

        // Especular: entorno prefiltrado en la direccion del reflejo, al mip
        // de su rugosidad, por la integral de la BRDF.
        // Anisotropo: el reflejo del entorno se estira como el brillo
        // (normal doblada, Filament / McAuley).
        vec3 reflection_normal = normal;
        if (surface_model.model == kShadingAnisotropic || surface_model.model == kShadingHair ||
            surface_model.model == kShadingGrass) {
            vec3 aniso_direction = surface_model.bitangent;
            vec3 aniso_tangent = cross(aniso_direction, view_direction);
            vec3 aniso_normal = cross(aniso_tangent, aniso_direction);
            float bend_amount = surface_model.model == kShadingHair    ? 0.8
                                : surface_model.model == kShadingGrass ? 0.6
                                                                       : surface_model.params.x;
            float bend = bend_amount * clamp(5.0 * roughness, 0.0, 1.0);
            reflection_normal = normalize(mix(normal, aniso_normal, bend));
        }
        vec3 reflected = reflect(-view_direction, reflection_normal);
        vec2 brdf = texture(brdf_lut, vec2(n_dot_v, roughness)).rg;
        vec3 energy = energyCompensation(brdf, f0);
        // Donde el SSR encontro algo, refleja la escena. Donde no (lo que
        // queda fuera de la pantalla o detras de la camara), la sonda de
        // reflexion, que es la escena vista desde cerca; sin sonda, el cielo
        // del IBL, que en un interior solo se ve por donde se ve el cielo
        // (visibilidad de la GI). Con el reflejo entero (ssr.a = 1: los rayos
        // en lo poco rugoso) el respaldo no se calcula: no aporta nada.
        //
        // Oclusion especular (Lagarde): el especular se ocluye mas que el
        // difuso en angulos rasantes. Solo para el respaldo: lo que encontro
        // el SSR ya ve sus oclusores (antes el reflejo salia oscurecido dos
        // veces junto a las paredes y bajo los muebles).
        float specular_ao = clamp(pow(n_dot_v + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao,
                                  0.0, 1.0);
        // GTAO: ademas, el cono visible de la normal doblada contra el reflejo.
        // La hierba no: su normal es casi la del suelo (no la de la brizna) y,
        // de refilon, el cono dejaba el reflejo del cielo en nada.
        if (gtao && surface_model.model != kShadingGrass) {
            specular_ao = min(specular_ao, bentSpecularOcclusion(bent_normal, reflected, ao, roughness));
        }
        vec4 ssr = texelFetch(ssr_map, ivec2(gl_FragCoord.xy), 0);
        vec3 reflected_light = ssr.rgb;
        if (ssr.a < 1.0) {
            vec3 fallback = surroundingsReflection(world_position, reflected, roughness, sky_visibility);
            reflected_light = mix(fallback * specular_ao, ssr.rgb, ssr.a);
        }
        vec3 specular_ibl = reflected_light * (f0 * brdf.x + brdf.y) * energy;
        // Oclusion del horizonte: con normal maps, el reflejo puede apuntar por
        // debajo de la superficie real y traer luz que alli no llega.
        float horizon = min(1.0 + dot(reflected, geometric_normal), 1.0);
        specular_ibl *= horizon * horizon;
        // Solo lo que encontro el reflejo (ssr.a) y nitido: lo rugoso ya se
        // emborrona y casi no se desplaza.
        reflection_luma = dot(specular_ibl, vec3(0.2126, 0.7152, 0.0722)) * ssr.a *
                          (1.0 - smoothstep(0.1, 0.4, roughness));

        color = diffuse_ibl * multiBounceAo(ao, albedo) + specular_ibl;
        // Tela: el sheen tambien con la luz del cielo (sobre todo de canto).
        if (surface_model.model == kShadingCloth) {
            vec3 sheen_color = mix(vec3(1.0), disneyTint(albedo), surface_model.params.y);
            color += diffuse_light * sheen_color * surface_model.params.x * (1.0 - metallic) *
                     (0.1 + 0.5 * schlickWeight(n_dot_v)) * ao;
        }
        // Barniz: su propio reflejo del entorno, nitido, encima de todo.
        if (surface_model.model == kShadingClearcoat && surface_model.params.x > 0.0) {
            float coat_fresnel = (0.04 + 0.96 * schlickWeight(n_dot_v)) * surface_model.params.x;
            vec3 coat_reflected = reflect(-view_direction, normal);
            vec4 traced = vec4(0.0);
#ifndef CRAMION_COMPAT
            if (lights.air_volume.w > 0.5) traced = texelFetch(coat_reflection, frag_pixel, 0);
#endif
            // Lo que ve la laca, por rayos; sin ellos, las sondas y el cielo (antes
            // solo el cielo: un coche no reflejaba nada de lo que tenia alrededor).
            vec3 coat_light = traced.a > 0.0 ? traced.rgb
                                             : surroundingsReflection(world_position, coat_reflected,
                                                                      surface_model.params.y, sky_visibility) * specular_ao;
            float coat_horizon = min(1.0 + dot(coat_reflected, geometric_normal), 1.0);
            vec3 coat = coat_light * coat_fresnel * coat_horizon * coat_horizon;
            color = color * (1.0 - coat_fresnel) + coat;
            if (traced.a > 0.0) {
                reflection_luma += dot(coat, vec3(0.2126, 0.7152, 0.0722)) *
                                   (1.0 - smoothstep(0.1, 0.4, surface_model.params.y));
            }
        }

        // --- Sombras por rayos (si el pase corrio): 1 = luces locales, 2 = sol ---
        int rt_flags = int(lights.rt_shadows.x + 0.5);
        bool rt_local = (rt_flags & 1) != 0;
        bool rt_sun = (rt_flags & 2) != 0;
        // 4: todo lo que proyecta sombra esta en la escena de rayos: los rayos
        // sustituyen a los mapas (PICA PICA) en vez del minimo de los dos.
        bool rt_replaces_maps = (rt_flags & 4) != 0;
        if (rt_flags != 0) {
            loadRtShadowNeighborhood(distance_to_camera_z, normal);
        }

        // --- Luz direccional (sol), con sombras en cascada ---
        float sun_n_dot_l = max(dot(normal, sun_direction), 0.0);
        shadow_leaf = surface_model.model == kShadingSubsurface && shadingThickness(surface_model) < 0.2;

        // Copas lejanas sin rayos (leaf_screen, mas abajo): lo que se tapan unas
        // hojas a otras y el mapa no ve.
        float leaf_screen = 1.0;
        int cascade_index = 0;
        float shadow = 1.0;
        // El pelo recibe luz envolvente (hairBrdf) hasta N.L = -1/3: ahi
        // tambien hace falta la sombra, o el pelo de espaldas al sol brilla
        // aunque el personaje este a la sombra de un edificio. La hierba
        // (grassBrdf) envuelve hasta N.L = -0.35.
        bool sun_lit = !sun_baked &&
                       (sun_n_dot_l > 0.0 ||
                        (surface_model.model == kShadingHair && dot(normal, sun_direction) > -0.34) ||
                        (surface_model.model == kShadingGrass && dot(normal, sun_direction) > -0.35));
        if (sun_lit && sun_from_lightmap) {
            // La sombra horneada ya va en relief_shadow (con su fuerza): sin
            // cascadas ni rayos; en PC, las sombras de contacto para el detalle
            // que el texel no resuelve.
            float geometric_n_dot_l = max(dot(geometric_normal, sun_direction), 0.0);
            shadow = 1.0;
            if (!kLite) {
                shadow = mix(1.0, contactShadow(viewFromDepth(v_uv, depth), mat3(camera.view) * geometric_normal,
                                                mat3(camera.view) * sun_direction, geometric_n_dot_l, 0.02,
                                                1.0e6),
                             shadows.params.y);
            }
        } else if (sun_lit) {
            float geometric_n_dot_l = max(dot(geometric_normal, sun_direction), 0.0);
            // Con rayos: la mas oscura de las dos. Los rayos ven el escenario y
            // el terreno con su forma exacta (sin acne ni sombras despegadas) y
            // mas alla de las cascadas (montanas que tapan el sol a kilometros);
            // el mapa, ademas, los personajes y los arboles que se mecen (la
            // hierba no proyecta en el mapa: su auto-sombra llega analitica en
            // relief_shadow). Casi de canto al sol (el borde entre luz y sombra de un
            // objeto) la malla de los rayos es de caras planas y se tapa a si
            // misma a trozos: ahi manda el mapa (y el propio N.L, que ya
            // oscurece).
            float traced_term = 1.0;
            // Cuanto manda el rayo frente al mapa al sustituirlo: nada casi de
            // canto al sol (ahi la malla plana de los rayos se tapa a trozos y
            // decide el mapa) y todo en cuanto la cara mira al sol.
            float traced_weight = 0.0;
            // Mas alla de las cascadas, el minimo del rayo y de los mapas
            // lejanos: el terreno de los rayos no es el mismo que dibuja la
            // camara (otro LOD) y en una ladera a la sombra la luz se colaba a
            // motas; el mapa no lo hace.
            bool beyond = distance_to_camera_z > shadows.split_distances[kShadowCascadeCount - 1] * 0.85;
            if (rt_sun) {
                float traced = rtLocalShadow(kRtSunId);
                if (traced >= 0.0) {
                    // (Hojas y hierba: su rayo sale ya fuera de ellas, vale entero.
                    // La piel, que tambien es translucida, no.)
                    bool thin_leaf = surface_model.model == kShadingGrass || shadow_leaf;
                    traced_weight = thin_leaf ? 1.0 : smoothstep(0.0, 0.12, geometric_n_dot_l);
                    traced_term = mix(1.0, traced, traced_weight);
                }
            }
            // Los rayos ya dicen sombra completa: el mapa no puede aclararla
            // (es el minimo), asi que no se lee (PCSS y sombras de contacto son
            // lo mas caro del sol). Salvo en la vista de cascadas, que las pinta.
            bool cascade_view = shadows.params.z > 0.5 && shadows.params.z < 1.5;
            if (rt_replaces_maps && traced_weight >= 1.0 && !cascade_view) {
                // Sustituyen: la sombra es la del rayo, sin PCSS ni sombras de
                // contacto encima (penumbras dobles, acne y despegadas del mapa).
                shadow = beyond ? min(traced_term, farShadow(world_position, geometric_normal, geometric_n_dot_l))
                                : traced_term;
            } else if (traced_term <= 0.0 && !cascade_view) {
                shadow = 0.0;
            } else {
                shadow = shadowFactor(world_position, geometric_normal, geometric_n_dot_l, true, cascade_index);
                // Detalle cercano que la cascada no resuelve. Se apaga antes de
                // que la cascada se desvanezca (85 % de su alcance, shadowFactor):
                // sola, sin la sombra grande, era una mancha negra suelta. La
                // hierba no: el depth de sus briznas es ruido (motas negras) y
                // su auto-sombra ya llega en relief_shadow.
                if (shadow > 0.02 && surface_model.model != kShadingGrass) {
                    float contact_view_depth = distance_to_camera_z;
                    shadow *= contactShadow(viewFromDepth(v_uv, depth), mat3(camera.view) * geometric_normal,
                                            mat3(camera.view) * sun_direction, geometric_n_dot_l,
                                            continuousCascadeTexel(contact_view_depth),
                                            shadows.split_distances[kShadowCascadeCount - 1] * 0.85);
                }
                shadow = min(shadow, traced_term);
            }
            // Copas lejanas sin rayos: con texeles mas grandes que un racimo de
            // hojas (o la funda de la copa) el mapa no ve como se tapan unas a
            // otras. De eso se ve mas cuanto mas de lado o a contraluz se mira
            // (con el sol a la espalda, casi todas las que se ven estan al sol).
            if (shadow_leaf && beyond && !rt_sun && far_shadow_texel > 0.0) {
                float facing = dot(view_direction, sun_direction) * 0.5 + 0.5;
                float end = shadows.split_distances[kShadowCascadeCount - 1];
                leaf_screen = mix(1.0, 0.15 + 0.7 * facing * sqrt(facing),
                                  smoothstep(end * 0.85, end, distance_to_camera_z) * smoothstep(0.2, 0.45, far_shadow_texel));
                shadow *= leaf_screen;
            }
            shadow = mix(1.0, shadow, shadows.params.y);
        }
        // Las nubes que pasan por delante del sol.
        shadow *= cloudShadow(world_position, sun_direction);
        // Las plantas y la hierba alta.
        float plant_light = 1.0;
#ifndef CRAMION_COMPAT
        if (!sun_baked && lights.plant_shadow[0].w > 0.0) {
            float turn = interleavedGradientNoise(gl_FragCoord.xy + 5.588238 * max(lights.environment.w, 0.0));
            plant_light = plantShadow(world_position, surface_model.model == kShadingGrass ? 1.0 : 0.0, turn, kLite ? 3 : 6);
            shadow *= plant_light;
        }
#endif
        // Y las piedras del propio material (auto-sombra del parallax), o la
        // transmitancia dentro de la masa de hierba u hojas.
        shadow *= relief_shadow;

        // El sol mide 0.53 grados: tangente de su radio angular.
        const float kSunSize = 0.00465;
        if (shadow > 0.0) {
            color += shade(sun_direction, sun_radiance, normal, view_direction, albedo, roughness,
                           metallic, f0, energy, kSunSize) *
                     shadow;
        }
        // Subsurface: el sol que atraviesa la hoja, la oreja o la cera. La
        // sombra es la de la cara de atras (un poco hacia dentro): una hoja fina
        // la tiene iluminada; un muro, no, y no deja pasar nada.
        // La hierba envuelve mas (grassBrdf): su translucidez entra antes.
        float translucent_gate = surface_model.model == kShadingGrass ? 0.35 : 0.2;
        if (!sun_baked && !sun_from_lightmap && translucent && dot(normal, sun_direction) < translucent_gate) {
            int back_cascade = 0;
            vec3 back_position = world_position - geometric_normal * translucent_thickness;
            // Lejos, el rayo o los mapas lejanos: sin ellos, la hierba y las copas
            // en la sombra de un monte brillaban a contraluz como a pleno sol.
            float traced_back = rt_sun ? rtLocalShadow(kRtSunId) : -1.0;
            float back_shadow = shadowFactor(back_position, -geometric_normal,
                                             max(dot(-geometric_normal, sun_direction), 0.0), true, back_cascade);
            if (traced_back >= 0.0) back_shadow = min(back_shadow, traced_back);
            back_shadow = mix(1.0, back_shadow * leaf_screen, shadows.params.y) * cloudShadow(world_position, sun_direction) *
                          plant_light;
            color += sun_radiance * disneyTranslucency(surface_model, normal, view_direction, sun_direction, albedo,
                                                       metallic) *
                     back_shadow;
        }
#ifndef CRAMION_COMPAT
        // Copas: el sol que se reparte entre las hojas (crownLight). Calibrado
        // con el path tracing del propio motor.
        if (!kLite && shadow_leaf && !sun_baked && !sun_from_lightmap && lights.sun_direction_intensity.w > 0.0) {
            color += sun_radiance * translucencyColor(surface_model, albedo) * albedo * shadingTranslucency(surface_model) *
                     kCrownScatter * crownLight(world_position) * cloudShadow(world_position, sun_direction);
        }
#endif

        // Luz de la luna y del cielo: la ven los bastones de noche. Las luces
        // locales, que se suman despues, conservan su color.
        color = rodVision(color);

        // --- Luces puntuales ---
        // Solo las de esta tesela de pantalla (las que la CPU ve caer en ella);
        // las demas no llegan a este pixel (estan fuera de su alcance).
        int point_count = min(lights.counts.x, kMaxPointLights);
        uint point_mask = point_count >= 32 ? 0xFFFFFFFFu : (1u << uint(point_count)) - 1u;
        if (lights.light_tiles.z != 0u) {
            uvec2 tile = min(uvec2(gl_FragCoord.xy) / max(lights.light_tiles.xy, uvec2(1u)),
                             lights.light_tiles.zw - uvec2(1u));
            uint t = tile.y * lights.light_tiles.z + tile.x;
            point_mask &= lights.point_tiles[t >> 2u][t & 3u];
        }
        for (int i = 0; i < point_count; ++i) {
            if ((point_mask & (1u << uint(i))) == 0u) {
                continue;
            }
            if (voxel_surface && lights.points[i].shadow.w > 0.5) {
                continue;  // luz de bloque sobre un voxel (ver voxel_surface)
            }
            vec3 to_light = lights.points[i].position_range.xyz - world_position;
            float distance_to_light = length(to_light);
            if (distance_to_light > lights.points[i].position_range.w) {
                continue;
            }

            vec3 light_direction = to_light / max(distance_to_light, 0.0001);
            float n_dot_l = dot(normal, light_direction);
            // Por detras solo cuenta la translucidez (subsurface).
            bool from_behind = n_dot_l <= 0.0;
            if (from_behind && !translucent) {
                continue;
            }
            vec3 shadow_position = from_behind ? world_position - geometric_normal * translucent_thickness : world_position;
            vec3 shadow_normal = from_behind ? -geometric_normal : geometric_normal;

            vec3 radiance = lights.points[i].color_intensity.rgb *
                            lights.points[i].color_intensity.a *
                            attenuation(distance_to_light, lights.points[i].position_range.w);

            float point_shadow = 1.0;
            int slot = shadowSlot(lights.points[i].shadow.x);
            if (slot >= 0 && local_shadows.params.z > 0.0) {
                point_shadow = pointShadow(slot, lights.points[i].position_range.xyz,
                                           shadow_position, shadow_normal,
                                           max(dot(shadow_normal, light_direction), 0.0));
                point_shadow = mix(1.0, point_shadow,
                                   local_shadows.params.z * local_shadows.point_params[slot].y *
                                       lights.points[i].shadow.y);
            }
            // Con rayos: la mas oscura de las dos (los rayos ven el escenario
            // real; el mapa, ademas, los personajes y el terreno).
            if (rt_local && !from_behind) {
                float rt = rtLocalShadow(i);
                // Casi de canto a la luz, el mapa y el N.L (ver el sol).
                float edge = smoothstep(0.0, 0.12, dot(geometric_normal, light_direction));
                if (rt >= 0.0) {
                    float traced = mix(1.0, rt, lights.points[i].shadow.y * edge);
                    // Con todo en la escena de rayos, sustituyen al mapa (salvo
                    // casi de canto, donde manda el mapa).
                    point_shadow = rt_replaces_maps && edge >= 1.0 ? traced : min(point_shadow, traced);
                }
            }

            // La bombilla tiene tamano (Radio de la fuente): su brillo en una
            // superficie pulida es un disco que se ensancha al acercarse, no un
            // punto infinitamente pequeno que parpadea.
            float point_size = lights.points[i].shadow.z / max(distance_to_light, 0.01);
            color += (from_behind ? radiance * disneyTranslucency(surface_model, normal, view_direction,
                                                                  light_direction, albedo, metallic)
                                  : shade(light_direction, radiance, normal, view_direction, albedo, roughness,
                                          metallic, f0, energy, min(point_size, 1.0))) *
                     point_shadow;
        }

        // --- Focos ---
        int spot_count = min(lights.counts.y, kMaxSpotLights);
        for (int i = 0; i < spot_count; ++i) {
            vec3 to_light = lights.spots[i].position_range.xyz - world_position;
            float distance_to_light = length(to_light);
            if (distance_to_light > lights.spots[i].position_range.w) {
                continue;
            }

            vec3 light_direction = to_light / max(distance_to_light, 0.0001);

            // Cono: 1 dentro del angulo interior, 0 fuera del exterior.
            float cosine = dot(-light_direction,
                               normalize(lights.spots[i].direction_intensity.xyz));
            float inner_cos = lights.spots[i].color_inner.a;
            float outer_cos = lights.spots[i].outer_shadow.x;
            float cone = clamp((cosine - outer_cos) / max(inner_cos - outer_cos, 0.0001),
                               0.0, 1.0);
            if (cone <= 0.0) {
                continue;
            }

            vec3 radiance = lights.spots[i].color_inner.rgb *
                            lights.spots[i].direction_intensity.w * cone * cone *
                            attenuation(distance_to_light, lights.spots[i].position_range.w);

            float n_dot_l = dot(normal, light_direction);
            bool from_behind = n_dot_l <= 0.0;
            if (from_behind && !translucent) {
                continue;
            }
            vec3 shadow_position = from_behind ? world_position - geometric_normal * translucent_thickness : world_position;
            vec3 shadow_normal = from_behind ? -geometric_normal : geometric_normal;

            float spot_shadow = 1.0;
            int slot = shadowSlot(lights.spots[i].outer_shadow.y);
            if (slot >= 0 && local_shadows.params.z > 0.0) {
                spot_shadow = spotShadow(slot, distance_to_light, shadow_position,
                                         shadow_normal,
                                         max(dot(shadow_normal, light_direction), 0.0));
                spot_shadow = mix(1.0, spot_shadow, local_shadows.params.z * lights.spots[i].outer_shadow.z);
            }
            if (rt_local && !from_behind) {
                float rt = rtLocalShadow(kMaxPointLights + i);
                float edge = smoothstep(0.0, 0.12, dot(geometric_normal, light_direction));
                if (rt >= 0.0) {
                    float traced = mix(1.0, rt, lights.spots[i].outer_shadow.z * edge);
                    spot_shadow = rt_replaces_maps && edge >= 1.0 ? traced : min(spot_shadow, traced);
                }
            }

            float spot_size = lights.spots[i].outer_shadow.w / max(distance_to_light, 0.01);
            color += (from_behind ? radiance * disneyTranslucency(surface_model, normal, view_direction,
                                                                  light_direction, albedo, metallic)
                                  : shade(light_direction, radiance, normal, view_direction, albedo, roughness,
                                          metallic, f0, energy, min(spot_size, 1.0))) *
                     spot_shadow;
        }

        // --- Luces por clusteres (las que no caben arriba) ---
        color += clusterLighting(world_position, normal, geometric_normal, view_direction, albedo, roughness, metallic,
                                 f0, energy, translucent, translucent_thickness, voxel_surface);

        // --- Emision propia (bloques luminosos, materiales emisivos) ---
        // Con lightmap lleva tambien su luz horneada: el SSAO la oscurece (lo
        // que diga "SSAO sobre lo horneado").
        color += lm_irradiance ? emission * mix(vec3(1.0), multiBounceAo(ssao, albedo), lights.probe_trust.w) : emission;
        // --- Sin luz (dominio Unlit, modelo 8): el color del material tal
        // cual mas su emision (en el modo compatible no hay modelo: con luz) ---
        if (surface_model.model == kShadingUnlit) {
            color = albedo + emission;
        }

        // --- Visualizacion de cascadas ---
        // Se sustituye el color, no se multiplica: mezclado con el albedo y las
        // luces no se distinguirian unas cascadas de otras.
        if (shadows.params.z > 0.5 && shadows.params.z < 1.5) {
            if (sun_n_dot_l <= 0.0) {
                // De espaldas al sol no se lee ningun mapa: el color de la que le
                // toca por distancia, en sombra (antes salian con el de la 0).
                cascade_index = kShadowCascadeCount;
                for (int i = kShadowCascadeCount - 1; i >= 0; --i) {
                    if (distance_to_camera_z < shadows.split_distances[i]) cascade_index = i;
                }
                shadow = 0.0;
            }
            color = kCascadeColors[cascade_index] * (0.25 + 0.75 * shadow);
        }
        // --- Vista Escena del editor: Unlit (el color del material, sin luz)
        // o Wireframe (el G-buffer solo tiene las lineas: claras) ---
        bool flat_view = shadows.params.z > 1.5;
        if (flat_view) {
            color = shadows.params.z > 2.5 ? vec3(0.75, 0.78, 0.82) : albedo + emission;
        }
        // Vistas de depuracion de los lightmaps (4): lo que escribio el G-buffer
        // (irradiancia, visibilidad del sol o las UV2); magenta oscuro = sin lightmap.
        if (shadows.params.z > 3.5) {
            color = lightmapped ? emission : vec3(0.25, 0.0, 0.25);
        }

        // --- El aire entre la camara y la superficie ---
        if (!flat_view) {
            color = surfaceAir(color, -view_direction, distance_to_camera, isnan(gi.a) ? 1.0 : clamp(gi.a, 0.0, 1.0));
        }
        surface_distance = distance_to_camera;
    }

#ifndef CRAMION_COMPAT
    // --- El volumen del aire: la niebla, el polvo y los volumenes de niebla,
    // con la luz del sol y las lamparas dentro, hasta lo que se ve ---
    if (lights.environment.y > 0.5) {
        // (Con camara ortografica los rayos son paralelos: la profundidad.)
        float along = camera.projection[2][3] == 0.0 ? linearDepth(depth) : length(world_position - camera.position.xyz);
        vec4 volume = depth >= 1.0 ? airSky(volumetric_map, v_uv)
                                   : airUntil(volumetric_map, v_uv, along, lights.air_volume.x, lights.air_volume.y);
        color = color * volume.a + volume.rgb;
    }
#endif

    // --- Las nubes que quedan delante: tapan el cielo (y el disco del sol), una
    // montana metida en ellas o, con la camara dentro o por encima, todo lo de
    // abajo (no en las vistas del editor sin luz) ---
    if (shadows.params.z < (depth < 1.0 ? 0.5 : 1.5)) {
        color = throughClouds(color, depth < 1.0 ? surface_distance : 1.0e9, cloud_sliding);
    }

    // Salida HDR lineal: composite.frag aplica exposicion, tono y gamma.
    // El destino es half float: por encima de 65504 se guarda +inf (el disco
    // del sol con el sol alto lo supera) y los filtros que lo leen (FSR, bloom)
    // lo convertian en NaN. Se limita aqui, en el origen.
    color = min(mix(color, vec3(0.0), isnan(color)), vec3(65504.0));
    // Vista principal: el alfa empieza a 0 y los transparentes acumulan en el
    // su opacidad (mascara reactiva del TAA y de FSR 3). La distancia solo la
    // usan las capturas de la sonda.
    // Los reflejos nitidos marcan cuanto pesan en el pixel (hasta 0.5: con la
    // mascara entera el TAA dejaba pasar el ruido que queda de los rayos).
    float reactive = 0.0;
    if (reflection_luma > 0.0) {
        float total_luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
        reactive = 0.5 * clamp(reflection_luma / max(total_luma, 1e-4), 0.0, 1.0);
    }
    reactive = max(reactive, 0.8 * cloud_sliding);
    out_color = vec4(color, camera.motion.z == 1u ? reactive : surface_distance);
}
#endif  // CRAMION_LIGHTING_UNLIT / CRAMION_LIGHTING_MOBILE
