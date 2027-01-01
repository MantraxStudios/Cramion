// Codigo comun del trazado de rayos por hardware (rt_gi.comp,
// rt_reflections.comp): la escena para los rayos, el lanzamiento con recorte
// por alfa y la luz que sale de un punto de impacto.
//
// Set 0 (por frame): camara, G-buffer, imagen del frame anterior, salida,
// luces y entorno. Set 1 (la escena, RayTracing): estructura de aceleracion,
// vertices, indices, materiales y todas las texturas.

#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require

// Deben coincidir con scene::kMaxPointLights y kMaxSpotLights.
const int kMaxPointLights = 32;
const int kMaxSpotLights = 8;
#include "placed_probe_types.glsl"

struct PointLightGpu {
    vec4 position_range;
    vec4 color_intensity;
    vec4 shadow;
};

struct SpotLightGpu {
    vec4 position_range;
    vec4 direction_intensity;
    vec4 color_inner;
    vec4 outer_shadow;
};

layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;
    uvec4 motion;  // w = rango de profundidad del arma en primera persona (bits de un float, 0 = no hay)
} camera;

layout(set = 0, binding = 1) uniform sampler2D g_depth;
layout(set = 0, binding = 2) uniform sampler2D g_normal;       // rg = normal, b = rugosidad
layout(set = 0, binding = 3) uniform sampler2D previous_color;  // HDR del frame anterior
layout(set = 0, binding = 4, rgba16f) uniform writeonly image2D output_image;

// Igual que en lighting.frag (GpuLights).
layout(set = 0, binding = 5) uniform LightBuffer {
    vec4 sun_direction_intensity;
    vec4 sun_color_ambient;
    vec4 ambient_color;
    vec4 sky_sun;
    vec4 sky_moon;
    ivec4 counts;
    PointLightGpu points[kMaxPointLights];
    SpotLightGpu spots[kMaxSpotLights];
    vec4 probes[2];
    vec4 clouds;
    vec4 environment;
    vec4 rain;   // x = humedad, y = charcos, z = segundos, w = error del LOD de la camara (m por m)
    vec4 flood;  // zona inundada: xy = centro (x, z), zw = radios
    vec4 cloud_shadow;  // sombra de las nubes (lighting_body.glsl)
    vec4 rt_shadows;    // (lighting_body.glsl)
    // (Lo que sigue hasta plant_shadow solo lo usa la iluminacion.)
    vec4 sky_map;
    vec4 sky_map_depth;
    vec4 probe_trust;
    vec4 sky_tint;
    vec4 fog_range;
    uvec4 light_tiles;
    uvec4 point_tiles[576];
    uvec4 placed_info;
    PlacedProbeGpu placed[kMaxPlacedProbes];
    vec4 air_volume;
    vec4 fog_color;
    vec4 plant_shadow[6];  // plant_shadow.glsl
    vec4 water_places[9];  // el agua (weather.covered): [0].x = nivel del mar; los lagos, de dos en dos
    vec4 water_lost;       // rgb = lo que se traga por metro, w = 1 si hay agua
    vec4 water_deep;
    vec4 water_shallow;
} lights;

// Sombra del sol de las plantas y la hierba alta, que no estan en la escena de
// rayos (TerrainPass::recordGrassShadow).
layout(set = 0, binding = 16) uniform sampler2DArrayShadow plant_shadow_map;
#include "plant_shadow.glsl"

// Separacion del origen de un rayo que sale de lo que ve la camara (G-buffer):
// la camara puede dibujar una malla simplificada (LOD) unos centimetros por
// dentro de la completa que tienen los rayos; sin cubrirlo, el rayo choca con
// el propio objeto (manchas oscuras en los reflejos y la GI que aparecen y
// desaparecen al cambiar el LOD, p. ej. con muchos objetos).
float gbufferRayBias(float distance_to_camera, float base) {
    return base + (0.002 + lights.rain.w * 1.5) * distance_to_camera;
}

// Entorno del cielo prefiltrado (IblProbe): lo que ve un rayo que no choca.
layout(set = 0, binding = 6) uniform samplerCube environment_map;

layout(push_constant) uniform PushConstants {
    mat4 previous_view_projection;
    vec4 params;  // x = numero de frame (0..1023), y = hay frame anterior valido
} push;

// --- La escena ---
struct RtVertex {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

struct RtMaterial {
    vec4 base_color;
    vec4 emissive;   // rgb = factor de emision
    vec4 params;     // x = metalicidad, y = rugosidad
    uint albedo_texture;
    uint metallic_roughness_texture;
    uint emissive_texture;
    uint flags;      // 1 = recortado por alfa, 2 = terreno con las fotos de su suelo (groundPhoto)
    vec4 uv_transform;  // tiling de las UV: xy = repeticion, zw = desplazamiento
};

layout(set = 1, binding = 0) uniform accelerationStructureEXT scene_tlas;
layout(std430, set = 1, binding = 1) readonly buffer RtVertices { RtVertex rt_vertices[]; };
layout(std430, set = 1, binding = 2) readonly buffer RtIndices { uint rt_indices[]; };
layout(std430, set = 1, binding = 3) readonly buffer RtTriangleMaterials { uint rt_triangle_materials[]; };
layout(std430, set = 1, binding = 4) readonly buffer RtMaterials { RtMaterial rt_materials[]; };
// Por modelo: x = primer triangulo de la geometria 0, y = de la geometria 1,
// z = lo que se suma al material de cada triangulo: las variantes de material
// usan los triangulos (y la BLAS) de su original con sus propios materiales.
layout(std430, set = 1, binding = 5) readonly buffer RtModels { uvec4 rt_models[]; };
layout(std430, set = 1, binding = 6) readonly buffer Irradiance { vec4 coefficients[9]; } irradiance_sh;
layout(set = 1, binding = 7) uniform sampler2D rt_textures[];

// --- Cache de radiancia en el mundo (ver "Cache de radiancia" mas abajo) ---
// Tabla hash: clave de la celda (0 = libre), lo sumado este frame (rgb en
// punto fijo, numero de muestras, edad) y lo resuelto (rgb = irradiancia / pi,
// w = frames acumulados). Deben coincidir con RayTracing.cpp.
struct CacheEntry {
    uint r;
    uint g;
    uint b;
    uint count;
    uint age;
    uint pad0;
    uint pad1;
    uint pad2;
};
layout(std430, set = 1, binding = 8) buffer CacheKeys { uint cache_keys[]; };
layout(std430, set = 1, binding = 9) buffer CacheAccum { CacheEntry cache_accum[]; };
layout(std430, set = 1, binding = 10) buffer CacheResolved { vec4 cache_resolved[]; };

// Los bloques (no estan en la TLAS): set 0, bindings 11 y 12.
#include "voxel_occupancy.glsl"

#include "rain_common.glsl"

const float kPi = 3.14159265;
const float kEmissiveIntensity = 6.0;  // igual que skinned.frag
const float kMaxRadiance = 30.0;
// Fraccion de cielo que se supone que ve un punto de impacto fuera de
// pantalla (no se traza un rayo mas para medirlo).
const float kHitSkyVisibility = 0.5;

float luminance(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 toLinear(vec3 color) {
    return pow(color, vec3(2.2));
}

float linearDepth(float depth) {
    return (camera.projection[3][2] - depth * camera.projection[3][3]) / (camera.projection[2][2] - depth * camera.projection[2][3]);
}

#include "depth_position.glsl"

// Desde la camara (ejes del mundo): para restar puntos vecinos sin redondeo.
vec3 viewOffsetFromDepth(vec2 uv, float depth) {
    return offsetFromDepth(camera.view, camera.projection, uv * 2.0 - 1.0, depth);
}

vec3 worldFromDepth(vec2 uv, float depth) {
    return camera.position.xyz + viewOffsetFromDepth(uv, depth);
}

vec3 decodeNormal(vec2 e) {
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    float t = max(-n.y, 0.0);
    n.x += n.x >= 0.0 ? -t : t;
    n.z += n.z >= 0.0 ? -t : t;
    return normalize(n);
}

// Normal de la cara real (la de los triangulos) a partir de la profundidad,
// sin el normal map. La del G-buffer lleva el relieve del material: separar el
// origen de un rayo a lo largo de ella lo podia meter por dentro de la
// superficie (sobre todo en el borde de la sombra de una malla de pocos
// poligonos, donde la normal suavizada y la de la cara no coinciden) y el rayo
// chocaba con el propio objeto: motas de sombra que cambiaban cada frame (el
// "hormigueo" sobre los objetos). Se usa el vecino de cada eje mas parecido en
// profundidad (no se mezclan dos superficies en un borde). `fallback` si no hay
// vecinos utiles.
vec3 gbufferGeometricNormal(ivec2 pixel, vec3 position, vec3 fallback) {
    ivec2 size = textureSize(g_depth, 0);
    float center_depth = texelFetch(g_depth, pixel, 0).r;
    // Arma en primera persona: su profundidad esta comprimida (lighting.frag).
    if (center_depth < uintBitsToFloat(camera.motion.w)) return fallback;
    float center_z = linearDepth(center_depth);
    vec3 center = viewOffsetFromDepth((vec2(pixel) + 0.5) / vec2(size), center_depth);
    vec3 axes[2];
    for (int axis = 0; axis < 2; ++axis) {
        ivec2 step_offset = axis == 0 ? ivec2(1, 0) : ivec2(0, 1);
        ivec2 forward = clamp(pixel + step_offset, ivec2(0), size - 1);
        ivec2 backward = clamp(pixel - step_offset, ivec2(0), size - 1);
        float depth_forward = texelFetch(g_depth, forward, 0).r;
        float depth_backward = texelFetch(g_depth, backward, 0).r;
        // En el borde de la imagen, el vecino que existe (el otro es el
        // propio pixel, recortado).
        // En una arista, el lado plano (como lighting.frag geometricNormal):
        // el mas parecido en profundidad podia ser la otra cara.
        ivec2 forward2 = clamp(pixel + 2 * step_offset, ivec2(0), size - 1);
        ivec2 backward2 = clamp(pixel - 2 * step_offset, ivec2(0), size - 1);
        bool use_forward;
        if (forward == pixel || backward == pixel) {
            use_forward = forward != pixel;
        } else if (forward2 != forward && backward2 != backward) {
            float error_forward = abs(2.0 * depth_forward - texelFetch(g_depth, forward2, 0).r - center_depth);
            float error_backward = abs(2.0 * depth_backward - texelFetch(g_depth, backward2, 0).r - center_depth);
            use_forward = error_forward <= error_backward;
        } else {
            use_forward = abs(linearDepth(depth_forward) - center_z) <= abs(linearDepth(depth_backward) - center_z);
        }
        ivec2 neighbor = use_forward ? forward : backward;
        float neighbor_depth = use_forward ? depth_forward : depth_backward;
        if (neighbor_depth >= 1.0 || neighbor == pixel) {
            return fallback;
        }
        vec3 neighbor_position = viewOffsetFromDepth((vec2(neighbor) + 0.5) / vec2(size), neighbor_depth);
        axes[axis] = (neighbor_position - center) * (use_forward ? 1.0 : -1.0);
    }
    vec3 n = cross(axes[0], axes[1]);
    float n_length = length(n);
    if (n_length < 1e-12) {
        return fallback;
    }
    n /= n_length;
    return dot(n, camera.position.xyz - position) < 0.0 ? -n : n;
}

// Numeros aleatorios por pixel para los rayos. El patron en pantalla es fijo
// (ruido de gradiente entrelazado, Jimenez 2014) y cada pixel avanza en el
// tiempo por la secuencia R2 (Roberts 2018, la version 2D de la razon
// aurea): sus muestras recorren el cuadrado de forma uniforme frame a frame.
// (Desplazar el patron por la pantalla cada frame, como antes, hacia que el
// ruido se viera deslizarse por las superficies.)
float spatialNoise(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

// Las dos dimensiones tienen que ser independientes. Antes las dos salian del
// mismo ruido con el pixel desplazado y, como dot() es lineal, eso solo suma
// una constante: y = fract(x + c). Todos los rayos de la pantalla salian por
// una sola espiral del hemisferio (y los de un mismo pixel, desplazamientos
// del mismo valor). Ahora: x e y con dos patrones distintos (ejes cambiados:
// otra forma lineal) y cada rayo (offset) con su propio indice en R2, que no
// se repite entre frames (16 indices por frame).
vec2 sampleNoise(vec2 pixel, float offset) {
    vec2 base = vec2(spatialNoise(pixel), spatialNoise(pixel.yx * vec2(1.0, -1.0) + vec2(5.588238, 13.71473)));
    float index = push.params.x * 16.0 + offset;
    return fract(base + index * vec2(0.7548776662, 0.5698402910));
}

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

float attenuation(float distance_to_light, float range) {
    float ratio = distance_to_light / max(range, 0.0001);
    float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
    return window * window / (distance_to_light * distance_to_light + 1.0);
}

uint rtTriangle(uint model, uint geometry, uint primitive) {
    return (geometry == 0u ? rt_models[model].x : rt_models[model].y) + primitive;
}

// Material de un triangulo visto desde una instancia de `model`.
uint rtMaterial(uint model, uint triangle) {
    return rt_triangle_materials[triangle] + rt_models[model].z;
}

// La UV con el tiling del material.
vec2 rtTiledUv(vec2 uv, RtMaterial material) {
    return uv * material.uv_transform.xy + material.uv_transform.zw;
}

vec2 rtTriangleUv(uint triangle, vec2 barycentrics) {
    RtVertex a = rt_vertices[rt_indices[triangle * 3u]];
    RtVertex b = rt_vertices[rt_indices[triangle * 3u + 1u]];
    RtVertex c = rt_vertices[rt_indices[triangle * 3u + 2u]];
    vec3 w = vec3(1.0 - barycentrics.x - barycentrics.y, barycentrics);
    return vec2(a.u, a.v) * w.x + vec2(b.u, b.v) * w.y + vec2(c.u, c.v) * w.z;
}

// Candidato de una geometria recortada por alfa: cuenta si el color base es
// opaco ahi (como el discard del raster, alfa >= 0.5).
bool candidateIsOpaque(rayQueryEXT query) {
    uint model = rayQueryGetIntersectionInstanceCustomIndexEXT(query, false);
    uint geometry = rayQueryGetIntersectionGeometryIndexEXT(query, false);
    uint primitive = rayQueryGetIntersectionPrimitiveIndexEXT(query, false);
    uint triangle = rtTriangle(model, geometry, primitive);
    RtMaterial material = rt_materials[rtMaterial(model, triangle)];
    vec2 uv = rtTiledUv(rtTriangleUv(triangle, rayQueryGetIntersectionBarycentricsEXT(query, false)), material);
    float alpha = textureLod(rt_textures[nonuniformEXT(material.albedo_texture)], uv, 0.0).a *
                  material.base_color.a;
    return alpha >= 0.5;
}

struct RtHit {
    vec3 position;
    vec3 normal;
    vec2 uv;
    uint material;
    float distance;
    vec3 direction;  // del rayo que llego
    bool front_face;  // el rayo llego por delante (antes de girar la normal hacia el)
    float uv_scale;   // log2 de las UV que caben en un metro de la cara (textureLevel)
};

void fillHit(uint model, uint geometry, uint primitive, vec2 barycentrics, float t, mat4x3 world_to_object,
             vec3 origin, vec3 direction, out RtHit hit);

// Mascaras de las instancias (RayTracing::kMask*).
const uint kMaskScenery = 0x01u;
const uint kMaskTerrain = 0x02u;
const uint kMaskFoliage = 0x04u;
const uint kMaskNoShadow = 0x08u;  // rigidos sin sombra: los rayos de sombra no los ven
const uint kMaskCharacter = 0x10u;  // personajes animados (BLAS deformada cada frame)
// Capas con sombra (RM2-capas, scene::rtInstanceMask): lo que el sol, las luces
// locales con capas propias o las dos dejan fuera de su sombra.
const uint kMaskLayerSunOut = 0x20u;
const uint kMaskLayerBothOut = 0x40u;
const uint kMaskLayerLocalOut = 0x80u;
const uint kMaskAll = 0xFFu;

// Material de un impacto en un bloque (voxel_occupancy.glsl): este bit mas
// el codigo de color de la celda. No es un indice de rt_materials.
const uint kVoxelMaterial = 0x80000000u;

bool isVoxelHit(RtHit hit) {
    return (hit.material & kVoxelMaterial) != 0u;
}

// El bloque mas cercano que `hit` (o que max_distance si no hay impacto): lo
// sustituye. Los bloques cuentan como terreno (kMaskTerrain).
bool voxelHitBefore(vec3 origin, vec3 direction, float max_distance, uint mask, inout RtHit hit) {
    if ((mask & kMaskTerrain) == 0u || !voxelGridActive()) return false;
    vec3 normal;
    uint code;
    float t = voxelTrace(origin, direction, max_distance, normal, code);
    if (t < 0.0) return false;
    hit.distance = t;
    hit.direction = direction;
    hit.position = origin + direction * t;
    hit.normal = normal;
    // Origen dentro del bloque: como una cara de atras (las sondas lo cuentan).
    hit.front_face = t > 0.0;
    hit.material = kVoxelMaterial | code;
    hit.uv = vec2(0.0);
    hit.uv_scale = 0.0;
    return true;
}

// Lanza un rayo y devuelve el primer impacto (con recorte por alfa). `mask`:
// que instancias ve.
bool traceRayMask(vec3 origin, vec3 direction, float max_distance, uint mask, out RtHit hit) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, scene_tlas, gl_RayFlagsNoneEXT, mask, origin, 0.0, direction,
                          max_distance);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) ==
                gl_RayQueryCandidateIntersectionTriangleEXT &&
            candidateIsOpaque(query)) {
            rayQueryConfirmIntersectionEXT(query);
        }
    }
    bool found = rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionTriangleEXT;
    // Los bloques, hasta lo que encontro la TLAS.
    float limit = found ? rayQueryGetIntersectionTEXT(query, true) : max_distance;
    if (voxelHitBefore(origin, direction, limit, mask, hit)) {
        return true;
    }
    if (!found) {
        return false;
    }
    fillHit(rayQueryGetIntersectionInstanceCustomIndexEXT(query, true), rayQueryGetIntersectionGeometryIndexEXT(query, true),
            rayQueryGetIntersectionPrimitiveIndexEXT(query, true), rayQueryGetIntersectionBarycentricsEXT(query, true),
            rayQueryGetIntersectionTEXT(query, true), rayQueryGetIntersectionWorldToObjectEXT(query, true), origin,
            direction, hit);
    return true;
}

bool traceRay(vec3 origin, vec3 direction, float max_distance, out RtHit hit) {
    return traceRayMask(origin, direction, max_distance, kMaskAll, hit);
}

// El impacto a partir de lo que da el hardware (ray query o hit object de un
// pipeline de rayos): posicion, normal (con la inversa traspuesta del objeto),
// UV y material.
void fillHit(uint model, uint geometry, uint primitive, vec2 barycentrics, float t, mat4x3 world_to_object,
             vec3 origin, vec3 direction, out RtHit hit) {
    uint triangle = rtTriangle(model, geometry, primitive);
    vec3 w = vec3(1.0 - barycentrics.x - barycentrics.y, barycentrics);

    // rt_models.w: personajes animados (RayTracing::setSkinnedInstances): sus
    // vertices deformados estan en otra region, a esa distancia de los del
    // modelo (los demas, 0). Las UV son las mismas: el alfa de los candidatos
    // (candidateIsOpaque) puede leer las del modelo.
    uint vertex_offset = rt_models[model].w;
    RtVertex a = rt_vertices[rt_indices[triangle * 3u] + vertex_offset];
    RtVertex b = rt_vertices[rt_indices[triangle * 3u + 1u] + vertex_offset];
    RtVertex c = rt_vertices[rt_indices[triangle * 3u + 2u] + vertex_offset];
    vec3 normal = vec3(a.nx, a.ny, a.nz) * w.x + vec3(b.nx, b.ny, b.nz) * w.y +
                  vec3(c.nx, c.ny, c.nz) * w.z;
    // Las normales se transforman con la inversa traspuesta: con la matriz
    // del objeto tal cual, una escala no uniforme las inclinaba y la luz de
    // los impactos salia mal orientada. n * M^-1 == (M^-1)^T * n.
    hit.distance = t;
    hit.direction = direction;
    hit.position = origin + direction * hit.distance;
    hit.normal = normalize(normal * mat3(world_to_object));
    // Mallas de una cara vistas por detras: la normal mira al rayo. Antes se
    // apunta de que lado llego (las sondas cuentan las caras de atras para
    // saber si estan dentro de una pared).
    hit.front_face = dot(hit.normal, direction) <= 0.0;
    if (!hit.front_face) {
        hit.normal = -hit.normal;
    }
    hit.material = rtMaterial(model, triangle);
    hit.uv = rtTiledUv(vec2(a.u, a.v) * w.x + vec2(b.u, b.v) * w.y + vec2(c.u, c.v) * w.z,
                       rt_materials[hit.material]);
    // Area en UV entre area en el mundo (el producto vectorial se transforma con
    // la inversa traspuesta por el determinante).
    vec2 tiling = rt_materials[hit.material].uv_transform.xy;
    vec2 along = (vec2(b.u, b.v) - vec2(a.u, a.v)) * tiling;
    vec2 aside = (vec2(c.u, c.v) - vec2(a.u, a.v)) * tiling;
    vec3 across = cross(vec3(b.px - a.px, b.py - a.py, b.pz - a.pz), vec3(c.px - a.px, c.py - a.py, c.pz - a.pz)) *
                  mat3(world_to_object) / max(abs(determinant(mat3(world_to_object))), 1e-20);
    hit.uv_scale = 0.5 * log2(max(abs(along.x * aside.y - along.y * aside.x), 1e-12) / max(length(across), 1e-12));
}

// Lo que mide en el impacto el haz del pixel (m): lo pone quien traza un reflejo.
// Con el, cada textura se lee en su mip justo (Akenine-Moller et al., "Texture
// Level of Detail Strategies for Real-Time Ray Tracing", 2019) y el suelo lleva
// sus fotos. 0 = luz rebotada: el mip que pida el rayo y su color medio.
float rt_width = 0.0;
// Nivel minimo de la imagen de la pantalla donde cae el rayo (rt_reflections.comp
// con kGlass: su copia trae mips al dia). Con ellos se filtra lo que abarca el haz
// alli; < 0 = sin mips, la imagen a su resolucion.
float rt_screen_level = -1.0;

float textureLevel(uint texture_index, RtHit hit, float lod) {
    if (rt_width <= 0.0) return lod;
    vec2 side = vec2(textureSize(rt_textures[nonuniformEXT(texture_index)], 0));
    return max(0.5 * log2(side.x * side.y) + hit.uv_scale + log2(rt_width), 0.0);
}

// El suelo de cerca, en lo que ve un reflejo. El color horneado de un terreno es
// un texel por metro: una ladera en la chapa de un coche salia como una mancha
// lisa, como si estuviera pintado de dos colores. Encima va la foto de la capa
// que manda en ese sitio (su numero, en el alfa) a la escala que toque, como
// terrain_layers.glsl pero de una lectura. `drawn`: sRGB; `n`: con su relieve.
const uint kGroundPhotos = 2u;

void groundPhoto(RtHit hit, RtMaterial ground, inout vec3 drawn, inout vec3 n) {
    if (rt_width <= 0.0 || (ground.flags & kGroundPhotos) == 0u) return;
    ivec2 side = textureSize(rt_textures[nonuniformEXT(ground.albedo_texture)], 0);
    vec3 p = vec3(hit.uv.x * ground.params.z, hit.position.y - ground.params.w, hit.uv.y * ground.params.z);
    // (El borde entre dos capas, roto: sin esto serian cuadros de un metro.)
    vec2 ragged = vec2(sin(p.x * 2.1 + p.z * 5.3) + sin(p.z * 3.7 - p.x * 1.3), sin(p.z * 2.3 - p.x * 4.9) + sin(p.x * 3.1 + p.z * 1.7)) * 0.3;
    ivec2 texel = clamp(ivec2(hit.uv * vec2(side) + ragged), ivec2(0), side - 1);
    float top = texelFetch(rt_textures[nonuniformEXT(ground.albedo_texture)], texel, 0).a;
    RtMaterial photo = rt_materials[hit.material + 1u + uint(top * 7.97)];
    float per_metre = photo.base_color.a;
    if (per_metre <= 0.0) return;
    // De arriba o de lado, como la pinta el terreno.
    vec3 m = abs(hit.normal);
    int face = m.y > 0.75 ? 0 : (m.x > m.z ? 1 : 2);
    vec2 uv = face == 0 ? p.xz : (face == 1 ? vec2(p.z, -p.y) : vec2(p.x, -p.y));
    float level = floor(clamp(0.5 * log2(max(rt_width * per_metre * (face == 0 ? 1.0 : 2.2), 1e-6) * 60.0) + 1.5, 0.0, 3.0));
    float k = per_metre * exp2(-2.0 * level);
    float size = float(textureSize(rt_textures[nonuniformEXT(photo.albedo_texture)], 0).x);
    vec3 apart = textureLod(rt_textures[nonuniformEXT(photo.albedo_texture)], uv * k, log2(max(rt_width * k * size, 1.0))).rgb -
                 photo.base_color.rgb;
    // (Ampliada: el dibujo, con poco color.)
    if (level > 0.5) apart = mix(vec3(dot(apart, vec3(0.3, 0.59, 0.11))), apart, face == 0 ? 0.4 : 0.7);
    drawn = clamp(drawn + apart * photo.emissive.rgb, 0.0, 1.0);
    if (photo.emissive.a > 0.0) {
        size = float(textureSize(rt_textures[nonuniformEXT(photo.metallic_roughness_texture)], 0).x);
        vec2 xy = textureLod(rt_textures[nonuniformEXT(photo.metallic_roughness_texture)], uv * k,
                             log2(max(rt_width * k * size, 1.0))).xy * 2.0 - 1.0;
        vec2 g = vec2(-xy.x, xy.y) / max(sqrt(max(1.0 - dot(xy, xy), 0.0)), 0.25) * photo.emissive.a *
                 exp2(level * (face == 0 ? -0.7 : -0.25));
        vec3 slope = face == 0 ? vec3(g.x, 0.0, g.y) : (face == 1 ? vec3(0.0, -g.y, g.x) : vec3(g.x, -g.y, 0.0));
        n = normalize(n - (slope - n * dot(n, slope)));
    }
}

// true si nada tapa el segmento (rayo de sombra: basta el primer impacto).
bool unoccludedMask(vec3 origin, vec3 direction, float max_distance, uint mask) {
    rayQueryEXT query;
    rayQueryInitializeEXT(query, scene_tlas, gl_RayFlagsTerminateOnFirstHitEXT, mask, origin,
                          0.0, direction, max_distance);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) ==
                gl_RayQueryCandidateIntersectionTriangleEXT &&
            candidateIsOpaque(query)) {
            rayQueryConfirmIntersectionEXT(query);
        }
    }
    if (rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
        return false;
    }
    // Y los bloques (por las dos caras: tapan aunque el rayo salga de dentro).
    return (mask & kMaskTerrain) == 0u || !voxelOccluded(origin, direction, max_distance);
}

// Rayo de sombra: no ve lo que no proyecta sombra (como los mapas de sombras).
bool unoccluded(vec3 origin, vec3 direction, float max_distance) {
    return unoccludedMask(origin, direction, max_distance, kMaskAll & ~kMaskNoShadow);
}

// Luz que sale de un punto de impacto hacia el rayo: emision + sol (con su
// rayo de sombra) + cielo + luces locales (sin sombra), sobre el difuso del
// material. `lod`: mip de las texturas (lejos o rugoso, mas alto).
//
// `from_screen`: si el punto esta en pantalla, se toma de la imagen del frame
// anterior (su luz completa, con reflejos y brillos). Solo para los reflejos,
// que dependen de la vista igual que esa imagen. La luz rebotada NO: los
// brillos y reflejos de esa imagen cambian con la camara, y su "rebote" se
// movia por los modelos al moverse (ademas de realimentarse frame a frame).
// -----------------------------------------------------------------------------
// Cache de radiancia en el mundo (como SHaRC de NVIDIA o la surface cache de
// Lumen, en una tabla hash).
//
// El mundo se parte en celdas (mas grandes lejos de la camara) y cada celda,
// por cada una de las 6 orientaciones de la normal, guarda la irradiancia que
// llega a esa superficie: cielo que ve de verdad + luz rebotada. La llenan
// los pixeles de la GI (lo que miden sus rayos) y, para lo que no esta en
// pantalla, rayos secundarios desde los puntos de impacto. Al chocar un rayo
// con una superficie se lee su celda en vez de suponer medio cielo: los
// rebotes se encadenan frame a frame (rebotes infinitos), los interiores no
// reciben cielo que no ven y el resultado es estable (la media vive en el
// mundo, no en los pixeles).

const uint kCacheSize = 1u << 19;   // entradas (potencia de dos)
const uint kCacheProbes = 8u;       // huecos que se prueban por clave
const float kCacheFixed = 256.0;    // punto fijo de la suma (atomicAdd en uint)

uint cacheHash(uint x) {
    // PCG (Jarzynski y Olano 2020).
    uint state = x * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// Hueco inicial y comprobacion (nunca 0) de la celda de un punto.
void cacheCell(vec3 position, vec3 normal, out uint slot, out uint check) {
    // Celdas de 25 cm hasta 8 m de la camara; el doble cada vez que se
    // dobla la distancia (una celda ocupa mas o menos lo mismo en pantalla).
    float distance_to_camera = length(position - camera.position.xyz);
    float level = clamp(floor(log2(max(distance_to_camera, 8.0) / 8.0)), 0.0, 12.0);
    float cell_size = 0.25 * exp2(level);
    ivec3 q = ivec3(floor(position / cell_size));
    // Orientacion: el eje dominante de la normal y su signo (6 caras).
    vec3 a = abs(normal);
    uint face = a.x > a.y && a.x > a.z ? (normal.x > 0.0 ? 0u : 1u)
              : (a.y > a.z ? (normal.y > 0.0 ? 2u : 3u) : (normal.z > 0.0 ? 4u : 5u));
    uint h = cacheHash(uint(q.x) + cacheHash(uint(q.y) + cacheHash(uint(q.z) + cacheHash(uint(level) * 6u + face))));
    slot = h & (kCacheSize - 1u);
    check = cacheHash(h ^ 0x9E3779B9u) | 1u;
}

float hitRandom(vec3 p, uint salt);

// Suma una estimacion de irradiancia (/ pi) a la celda del punto.
void cacheAdd(vec3 position, vec3 normal, vec3 irradiance) {
    if (any(isnan(irradiance)) || any(isinf(irradiance))) {
        return;
    }
    uint slot;
    uint check;
    cacheCell(position, normal, slot, check);
    // Redondeo con ruido (sin sesgo): con "+ 0.5" lo que no llegaba a medio
    // paso (1/512: el cielo de noche, un interior oscuro) se quedaba en 0 en
    // cada muestra y la celda salia negra. Asi la media de muchas muestras es
    // la de verdad.
    uvec3 value = uvec3(min(irradiance, vec3(kMaxRadiance)) * kCacheFixed + hitRandom(position, 0xCAC4Eu));
    // La clave puede estar mas alla de un hueco vacio (una entrada caducada
    // en medio de su cadena se borra): se busca en todos los huecos y solo si
    // no esta se ocupa el primero libre. Si no, la celda se duplicaba y su
    // historia volvia a empezar.
    uint first_free = kCacheProbes;
    for (uint i = 0u; i < kCacheProbes; ++i) {
        uint index = (slot + i) & (kCacheSize - 1u);
        uint key = cache_keys[index];
        if (key == check) {
            atomicAdd(cache_accum[index].r, value.r);
            atomicAdd(cache_accum[index].g, value.g);
            atomicAdd(cache_accum[index].b, value.b);
            atomicAdd(cache_accum[index].count, 1u);
            return;
        }
        if (key == 0u && first_free == kCacheProbes) first_free = i;
    }
    for (uint i = first_free; i < kCacheProbes; ++i) {
        uint index = (slot + i) & (kCacheSize - 1u);
        uint previous = atomicCompSwap(cache_keys[index], 0u, check);
        if (previous == 0u || previous == check) {
            atomicAdd(cache_accum[index].r, value.r);
            atomicAdd(cache_accum[index].g, value.g);
            atomicAdd(cache_accum[index].b, value.b);
            atomicAdd(cache_accum[index].count, 1u);
            return;
        }
    }
}

// Irradiancia (/ pi) guardada en la celda del punto; false si aun no hay.
bool cacheLookup(vec3 position, vec3 normal, out vec3 irradiance) {
    uint slot;
    uint check;
    cacheCell(position, normal, slot, check);
    for (uint i = 0u; i < kCacheProbes; ++i) {
        uint index = (slot + i) & (kCacheSize - 1u);
        uint key = cache_keys[index];
        // Sin parar en el primer hueco vacio: puede ser una entrada caducada
        // en medio de la cadena (ver cacheAdd).
        if (key == check) {
            vec4 resolved = cache_resolved[index];
            irradiance = resolved.rgb;
            return resolved.w > 0.0;
        }
    }
    irradiance = vec3(0.0);
    return false;
}

// Numero aleatorio de un punto del mundo y del frame (elegir una luz en un
// impacto: no hay pixel al que atarlo).
float hitRandom(vec3 p, uint salt) {
    uvec3 q = floatBitsToUint(p);
    uint h = cacheHash(q.x ^ cacheHash(q.y ^ cacheHash(q.z ^ cacheHash(uint(push.params.x) * 0x9E3779B9u + salt))));
    return float(h) * (1.0 / 4294967296.0);
}

// --- El agua ---
// No esta en la escena de rayos: sin contarla, la arena del fondo del mar alumbraba lo
// que sale del agua como si estuviera al sol, y lo medio hundido se veia blanquecino.
// Altura de la superficie en la vertical de `p` (-1e9 = ahi no hay agua).
float waterLevelAt(vec3 p) {
    float level = lights.water_places[0].x;
    for (int i = 1; i < 9; i += 2) {
        vec4 place = lights.water_places[i];
        vec4 size = lights.water_places[i + 1];
        if (size.w < 0.5) break;
        vec2 d = p.xz - place.xz;
        float c = cos(place.w);
        float s = sin(place.w);
        if (abs(d.x * c - d.y * s) < size.x && abs(d.x * s + d.y * c) < size.y) level = max(level, size.z);
    }
    return level;
}

// Lo que queda de `radiance` tras venir `reach` m por `direction` hasta `from`, con el agua del camino.
vec3 throughWater(vec3 from, vec3 direction, float reach, vec3 radiance) {
    if (lights.water_lost.w < 0.5) return radiance;
    vec3 end = from + direction * reach;
    float level = waterLevelAt(end);
    float end_depth = level - end.y;
    if (end_depth <= 0.0) return radiance;
    float start_depth = max(level - from.y, 0.0);
    bool enters = from.y > level;
    float inside = enters ? min(reach, end_depth / max(-direction.y, 1e-3)) : reach;
    vec3 lost = lights.water_lost.rgb;
    // La luz que alumbra lo de abajo tambien ha bajado por el agua.
    radiance *= exp(-lost * (inside + min(end_depth, 200.0)));
    vec3 up = vec3(0.0, 1.0, 0.0);
    vec3 sun = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w * max(-normalize(lights.sun_direction_intensity.xyz).y, 0.0);
    vec3 own = mix(lights.water_deep.rgb, lights.water_shallow.rgb * 0.5, exp(-0.5 * end_depth)) * (sun * 0.35 + irradianceSh(up));
    radiance += own * (1.0 - exp(-lost * inside)) * exp(-lost * start_depth * 0.7);
    if (enters) {
        float mirrors = waterFresnel(-direction.y);
        radiance = radiance * (1.0 - mirrors) + textureLod(environment_map, reflect(direction, up), 2.0).rgb * mirrors;
    }
    return radiance;
}

// Un rayo que no da con nada, hacia abajo y con agua en medio: ve agua, no el suelo del cielo.
bool waterMiss(vec3 from, vec3 direction, out vec3 radiance) {
    radiance = vec3(0.0);
    if (lights.water_lost.w < 0.5 || direction.y > -0.01) return false;
    float level = waterLevelAt(from);
    float reach = max(from.y - level, 0.0) / -direction.y + 100.0;
    if (level < -1.0e8 || waterLevelAt(from + direction * (reach - 99.0)) < -1.0e8) return false;
    radiance = throughWater(from, direction, reach, vec3(0.0));
    return true;
}

vec3 dryRadiance(RtHit hit, float lod, bool from_screen, out bool as_seen) {
    as_seen = false;
    // --- En pantalla: la imagen del frame anterior ---
    vec4 clip = camera.view_projection * vec4(hit.position, 1.0);
    if (from_screen && clip.w > 0.0 && push.params.y > 0.5) {
        vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
        if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)))) {
            ivec2 size = textureSize(g_depth, 0);
            ivec2 texel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
            float scene_depth = linearDepth(texelFetch(g_depth, texel, 0).r);
            float apart = abs(scene_depth - clip.w);
            float slack = 0.02 * clip.w + 0.05;
            bool seen = apart < slack;
            // El terreno de los rayos es mas basto que el que se dibuja y va por
            // debajo (VulkanRendererRayScene.cpp): hasta un tercio de su celda, si
            // la cara mira hacia el mismo lado.
            if (!seen && !isVoxelHit(hit) && (rt_materials[hit.material].flags & kGroundPhotos) != 0u) {
                seen = apart < slack + min(rt_materials[hit.material].params.z / 1500.0, 0.8) &&
                       dot(decodeNormal(texelFetch(g_normal, texel, 0).rg), hit.normal) > 0.6;
            }
            if (seen) {
                vec4 previous_clip = push.previous_view_projection * vec4(hit.position, 1.0);
                vec2 previous_uv = previous_clip.xy / previous_clip.w * 0.5 + 0.5;
                if (previous_clip.w > 0.0 && all(greaterThanEqual(previous_uv, vec2(0.0))) &&
                    all(lessThanEqual(previous_uv, vec2(1.0)))) {
                    float level = 0.0;
                    if (rt_screen_level >= 0.0) {
                        float texel_size = 2.0 * clip.w / (abs(camera.projection[1][1]) * float(size.y));
                        level = max(rt_screen_level, log2(max(rt_width / texel_size, 1.0)));
                    }
                    as_seen = true;  // (ya con el agua que la camara tiene delante)
                    return min(textureLod(previous_color, previous_uv, level).rgb,
                               vec3(kMaxRadiance));
                }
            }
        }
    }

    // --- Fuera de pantalla: se calcula ---
    // Un bloque: su color de la ocupacion, rugoso y sin emision.
    bool voxel_hit = isVoxelHit(hit);
    RtMaterial material;
    vec3 albedo;
    vec3 n = hit.normal;
    vec3 relief = n;  // con el de la foto del suelo: solo para el sol
    if (voxel_hit) {
        material.base_color = vec4(1.0);
        material.emissive = vec4(0.0);
        material.params = vec4(0.0, 0.9, 0.0, 0.0);
        material.albedo_texture = 0u;
        material.metallic_roughness_texture = 0u;
        material.emissive_texture = 0u;
        material.flags = 0u;
        material.uv_transform = vec4(1.0, 1.0, 0.0, 0.0);
        albedo = voxelAlbedo(hit.material & 255u);
    } else {
        material = rt_materials[hit.material];
        vec3 drawn = textureLod(rt_textures[nonuniformEXT(material.albedo_texture)], hit.uv,
                                textureLevel(material.albedo_texture, hit, lod)).rgb;
        groundPhoto(hit, material, drawn, relief);
        albedo = toLinear(drawn) * material.base_color.rgb;
    }
    vec3 origin = hit.position + n * 0.02;
    // Metalicidad y rugosidad de una sola lectura, y ninguna si el material
    // no es metalico y no hay agua (la rugosidad solo la usa la lluvia): con
    // factor 0 la textura no cambia nada.
    bool wet_surface = (lights.rain.x > 0.0 || lights.rain.y > 0.0 || lights.flood.z > 0.0) && n.y > 0.3;
    vec4 metal_rough = (material.params.x > 0.0 || wet_surface) && !voxel_hit
                           ? textureLod(rt_textures[nonuniformEXT(material.metallic_roughness_texture)], hit.uv,
                                        textureLevel(material.metallic_roughness_texture, hit, lod))
                           : vec4(1.0);
    float metallic = clamp(material.params.x * metal_rough.b, 0.0, 1.0);

    // --- Lluvia: el mismo agua que pinta skinned.frag (rain_common.glsl) ---
    // Un reflejo que cae en un charco fuera de pantalla ve el charco: lo de
    // debajo, oscurecido, y encima el espejo del agua reflejando el cielo.
    float water_fresnel = 0.0;
    vec3 water_reflection = vec3(0.0);
    if (wet_surface) {
        float puddle = puddleLevel(hit.position.xz, lights.rain.y);
        float flood = floodLevel(hit.position.xz, lights.flood);
        // A la intemperie: aqui no hay mapa de lluvia, se pregunta con un
        // rayo hacia arriba. Solo donde hay charco (que bajo techo no
        // existe): lanzarlo en cada impacto con lluvia costaba un rayo mas
        // en casi todos los rayos de la GI y los reflejos. Para el simple
        // oscurecimiento por humedad de un rebote, suponer intemperie no se
        // nota.
        float exposed = 1.0;
        if (puddle > 0.0 && n.y > 0.9) {
            exposed = unoccluded(origin, vec3(0.0, 1.0, 0.0), 200.0) ? 1.0 : 0.0;
        }
        float facing_up = smoothstep(0.3, 0.85, n.y);
        float flat_ground = smoothstep(0.92, 0.98, n.y);
        float level = max(puddle * exposed, flood) * flat_ground * (1.0 - metallic * 0.5);
        // Sin normal map: la altura sale solo del brillo (en sRGB, como en
        // skinned.frag) y de una cara plana.
        float brightness = luminance(pow(albedo, vec3(1.0 / 2.2)));
        float height = 0.55 * smoothstep(0.05, 0.45, brightness) + 0.45;
        float water = waterCoverage(level, height);
        float wet = max(lights.rain.x * exposed * mix(0.25, 1.0, facing_up),
                        clamp(level * 3.0, 0.0, 1.0));

        float roughness = clamp(material.params.y * metal_rough.g, 0.04, 1.0);
        albedo *= wetFactors(roughness, metallic, wet).x;
        albedo *= mix(vec3(1.0), exp(-kPuddleAbsorption * 2.0 * waterDepth(level, height)), water);
        if (water > 0.0) {
            vec3 mirror = reflect(hit.direction, vec3(0.0, 1.0, 0.0));
            water_fresnel = waterFresnel(-hit.direction.y) * water;
            water_reflection = textureLod(environment_map, mirror, 0.0).rgb * water_fresnel;
        }
    }

    // Los metales no tienen difuso; su reflejo se aproxima con algo de su
    // color (sin trazar otro rayo).
    vec3 diffuse = albedo * (1.0 - metallic) + albedo * metallic * 0.25;

    // La emision solo si el material emite (factor 0: la textura no importa).
    vec3 radiance = vec3(0.0);
    if (any(greaterThan(material.emissive.rgb, vec3(0.0)))) {
        radiance = toLinear(textureLod(rt_textures[nonuniformEXT(material.emissive_texture)], hit.uv,
                                       textureLevel(material.emissive_texture, hit, lod)).rgb) *
                   material.emissive.rgb * kEmissiveIntensity;
    }

    // Sol (o luna), con sombra.
    vec3 to_light = -normalize(lights.sun_direction_intensity.xyz);
    float n_dot_l = dot(relief, to_light);
    // ambient_color.w: fuerza de la sombra del sol (0 = sin sombra).
    if (n_dot_l > 0.0) {
        float visibility = lights.ambient_color.w <= 0.0 || unoccluded(origin, to_light, 10000.0)
                               ? 1.0
                               : 1.0 - lights.ambient_color.w;
        // (Las plantas no estan en la escena de rayos: su mapa.)
        visibility *= plantShadow(hit.position, 0.0, 0.37, 2);
        vec3 sun = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
        radiance += diffuse * sun * n_dot_l * visibility;
    }

    // Cielo y luz rebotada que llegan a este punto: de la cache de radiancia
    // (lo medido ahi: el cielo que ve de verdad y los rebotes anteriores). Sin
    // dato aun, la aproximacion de antes: medio cielo visible.
    vec3 cached;
    vec3 ambient = cacheLookup(hit.position, n, cached) ? cached : irradianceSh(n) * kHitSkyVisibility;
    // Y el relleno minimo de noche de lighting.frag.
    radiance += diffuse * (ambient + toLinear(lights.ambient_color.rgb) * lights.sun_color_ambient.a *
                                         (1.0 - lights.sky_sun.w) * 0.25);

    // Luces locales: lo que aporta cada una sin sombra y UNA de ellas, elegida
    // al azar segun lo que aporta (muestreo por reservorio con un solo numero),
    // con su rayo de sombra. Su aporte entre su probabilidad estima el de
    // todas sin sesgo (el ruido lo limpia el filtro de la GI). Antes no habia
    // rayo: la luz de una bombilla atravesaba las paredes en la luz rebotada
    // y en los reflejos.
    float pick = hitRandom(hit.position, 0x51u);
    float weight_sum = 0.0;
    vec3 chosen_light = vec3(0.0);
    float chosen_weight = 0.0;
    vec3 chosen_position = vec3(0.0);
    float chosen_reach = 0.0;
    float chosen_strength = 0.0;
    int point_count = min(lights.counts.x, kMaxPointLights);
    int spot_count = min(lights.counts.y, kMaxSpotLights);
    for (int i = 0; i < point_count + spot_count; ++i) {
        bool spot = i >= point_count;
        int index = spot ? i - point_count : i;
        vec3 position = spot ? lights.spots[index].position_range.xyz : lights.points[index].position_range.xyz;
        float range = spot ? lights.spots[index].position_range.w : lights.points[index].position_range.w;
        vec3 to_light = position - hit.position;
        float d = length(to_light);
        if (d > range) continue;
        vec3 l = to_light / max(d, 0.0001);
        float nl = max(dot(n, l), 0.0);
        if (nl <= 0.0) continue;
        vec3 light;
        float strength;
        float bulb;
        if (spot) {
            float cosine = dot(-l, normalize(lights.spots[index].direction_intensity.xyz));
            float inner_cos = lights.spots[index].color_inner.a;
            float outer_cos = lights.spots[index].outer_shadow.x;
            float cone = clamp((cosine - outer_cos) / max(inner_cos - outer_cos, 0.0001), 0.0, 1.0);
            light = diffuse * lights.spots[index].color_inner.rgb * lights.spots[index].direction_intensity.w *
                    cone * cone * attenuation(d, range) * nl;
            strength = lights.spots[index].outer_shadow.z;
            bulb = lights.spots[index].outer_shadow.w;
        } else {
            light = diffuse * lights.points[index].color_intensity.rgb * lights.points[index].color_intensity.a *
                    attenuation(d, range) * nl;
            strength = lights.points[index].shadow.y;
            bulb = lights.points[index].shadow.z;
        }
        float weight = luminance(light);
        if (weight <= 0.0) continue;
        weight_sum += weight;
        float p = weight / weight_sum;
        if (pick < p) {
            chosen_light = light;
            chosen_weight = weight;
            chosen_position = position;
            chosen_reach = max(d - max(0.2, bulb), 0.0);
            chosen_strength = strength;
            pick /= p;
        } else {
            pick = (pick - p) / max(1.0 - p, 1e-6);
        }
    }
    if (chosen_weight > 0.0) {
        float visible = 1.0;
        if (chosen_strength > 0.0 && chosen_reach > 0.0) {
            vec3 l = normalize(chosen_position - origin);
            visible = unoccluded(origin, l, chosen_reach) ? 1.0 : 1.0 - chosen_strength;
        }
        radiance += chosen_light * (weight_sum / chosen_weight) * visible;
    }

    // La lamina de agua refleja una parte (Fresnel) y deja pasar el resto.
    radiance = radiance * (1.0 - water_fresnel) + water_reflection;
    return min(radiance, vec3(kMaxRadiance));
}

vec3 hitRadiance(RtHit hit, float lod, bool from_screen) {
    bool as_seen;
    vec3 radiance = dryRadiance(hit, lod, from_screen, as_seen);
    if (as_seen) return radiance;
    return min(throughWater(hit.position - hit.direction * hit.distance, hit.direction, hit.distance, radiance), vec3(kMaxRadiance));
}
