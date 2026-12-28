#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: sombreado de la superficie (pantalla completa).
//
//   - Fresnel exacto con el indice de refraccion de cada liquido.
//   - Lo que se ve a traves: el rayo refractado se SIGUE por el volumen de
//     densidad (fluid_volume.comp): absorbe segun los metros de liquido que
//     atraviesa de verdad, dispersa la luz que llega a cada punto (del sol y
//     del cielo, por su espesor), y sale por la otra cara refractandose otra
//     vez o reflejandose por dentro (reflexion total); lo que hay fuera se
//     busca en la profundidad de la escena. Con otra gota o la pileta detras,
//     sigue por ellas.
//   - Reflejo: la escena en pantalla y, si no esta, la sonda o el cielo.
//   - Brillo del sol y de las luces locales, con la rugosidad de cada liquido
//     y la de los rizos que no caben en un pixel.
//   - Rizos: ondas mas finas que las particulas donde el liquido se mueve.
//
// Escribe tambien el vector de movimiento del liquido: sin el, el TAA y los
// escaladores usaban el del fondo y dejaban estela.

#include "fluid_surface_common.glsl"

layout(set = 0, binding = 23) uniform sampler2D fluid_front;
layout(set = 0, binding = 24) uniform usampler2D fluid_material;
layout(set = 0, binding = 25) uniform sampler2D fluid_normal;
layout(set = 0, binding = 26) uniform sampler2D fluid_shape;
layout(set = 0, binding = 27) uniform sampler2D fluid_moving;

// --- Set 1: el del vidrio (VulkanRenderer::updateGlassDescriptors) ---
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
layout(set = 1, binding = 1) uniform LightBuffer {
    vec4 sun_direction_intensity;
    vec4 sun_color_ambient;
    vec4 ambient_color;
    vec4 sky_sun;
    vec4 sky_moon;
    ivec4 counts;
    PointLightGpu points[32];
    SpotLightGpu spots[8];
    vec4 probes[2];
    vec4 clouds;
    vec4 environment;
} lights;

const int kShadowCascadeCount = 4;
layout(set = 1, binding = 2) uniform ShadowBuffer {
    mat4 light_view_projection[kShadowCascadeCount];
    vec4 split_distances;
    vec4 texel_world_sizes;
    vec4 params;
    mat4 far_view_projection[4];  // sombras lejanas (far_shadows.glsl)
    vec4 far_texels;
    vec4 far_params;
} shadows;
layout(set = 1, binding = 3) uniform sampler2DArrayShadow shadow_map;
#define FAR_SHADOW_MAP shadow_map
#include "far_shadows.glsl"
layout(set = 1, binding = 4) uniform sampler2D g_depth;
layout(set = 1, binding = 5) uniform sampler2D scene_color;
layout(set = 1, binding = 6) uniform samplerCube environment_map;
layout(set = 1, binding = 7) uniform samplerCube reflection_probe_0;
layout(set = 1, binding = 8) uniform samplerCube reflection_probe_1;
#define CLUSTER_SET 1
#define CLUSTER_LIGHTS_BINDING 10
#define CLUSTER_GRID_BINDING 11
#define CLUSTER_TRANSLUCENT
#include "light_clusters.glsl"

#define TRANSPARENT_FOG_SET 2
#include "transparent_fog_common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec2 out_velocity;

const float kPi = 3.14159265;
const float kMaxRadiance = 40.0;

vec3 toLinear(vec3 c) { return pow(c, vec3(2.2)); }

float viewDepth(float depth) {
    return (ff.projection[3][2] - depth * ff.projection[3][3]) / (ff.projection[2][2] - depth * ff.projection[2][3]);
}
vec3 g_forward;
float depthOf(vec3 world) { return dot(world - ff.camera.xyz, g_forward); }

bool toScreen(vec3 world, out vec2 uv) {
    vec4 clip = ff.view_projection * vec4(world, 1.0);
    uv = clip.xy / max(clip.w, 1.0e-4) * 0.5 + 0.5;
    return clip.w > 0.01 && all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
}
float sceneDepth(vec2 uv) { return textureLod(g_depth, uv, 0.0).r; }
vec3 sceneColor(vec2 uv) { return min(textureLod(scene_color, uv, 0.0).rgb, vec3(kMaxRadiance)); }

// Lo que se ve en una direccion si la escena no esta en pantalla: la sonda de
// la camara o el cielo.
vec3 surroundings(vec3 direction, float lod) {
    vec3 sky = textureLod(environment_map, direction, lod).rgb;
    float weight = lights.probes[0].w + lights.probes[1].w;
    if (weight > 0.001) {
        vec3 probe = vec3(0.0);
        if (lights.probes[0].w > 0.001) probe += textureLod(reflection_probe_0, direction, lod).rgb * lights.probes[0].w;
        if (lights.probes[1].w > 0.001) probe += textureLod(reflection_probe_1, direction, lod).rgb * lights.probes[1].w;
        sky = probe / weight;
    }
    return min(sky, vec3(kMaxRadiance));
}

// Afina un choque entre dos puntos del rayo (delante y detras de la escena).
// `off`: lo que falta hasta lo que se ve alli. Si no es casi nada, el rayo no choco: paso por detras de un borde.
vec2 refineHit(vec3 before, vec3 after, out float off) {
    vec2 uv = vec2(0.5);
    for (int k = 0; k < 5; ++k) {
        vec3 middle = 0.5 * (before + after);
        toScreen(middle, uv);
        if (depthOf(middle) > viewDepth(sceneDepth(uv))) after = middle;
        else before = middle;
    }
    toScreen(after, uv);
    off = abs(depthOf(after) - viewDepth(sceneDepth(uv)));
    return uv;
}

vec3 sceneWorld(vec2 uv) {
    vec4 v = ff.inverse_projection * vec4(uv * 2.0 - 1.0, sceneDepth(uv), 1.0);
    return (ff.inverse_view * vec4(v.xyz / v.w, 1.0)).xyz;
}

// Lo solido que toca el liquido donde el rayo llega a su cara: el liquido llega hasta el, no hay aire en medio. Se mide en
// perpendicular a lo solido (en profundidad de camara fallaba al mirar de lado y el rayo se escapaba al cielo por debajo).
bool touchesSolid(vec3 crossing, vec3 direction, float reach, out vec2 uv, out float metres) {
    metres = 0.0;
    if (!toScreen(crossing, uv) || sceneDepth(uv) >= 1.0) return false;
    vec3 solid = sceneWorld(uv);
    vec2 e = ff.viewport.zw * 1.5;
    // (De los dos lados, el que siga en la misma superficie.)
    vec3 x0 = solid - sceneWorld(uv - vec2(e.x, 0.0));
    vec3 x1 = sceneWorld(uv + vec2(e.x, 0.0)) - solid;
    vec3 y0 = solid - sceneWorld(uv - vec2(0.0, e.y));
    vec3 y1 = sceneWorld(uv + vec2(0.0, e.y)) - solid;
    vec3 n = cross(dot(x0, x0) < dot(x1, x1) ? x0 : x1, dot(y0, y0) < dot(y1, y1) ? y0 : y1);
    float len = length(n);
    if (len < 1.0e-12) return false;
    n /= len;
    if (dot(n, solid - ff.camera.xyz) > 0.0) n = -n;
    float gap = dot(crossing - solid, n);
    float toward = -dot(direction, n);
    if (gap < -0.6 * reach || gap > reach || toward < 0.02) return false;
    metres = min(max(gap, 0.0) / toward, 6.0 * reach);
    vec2 there;
    if (toScreen(crossing + direction * metres, there) && abs(dot(sceneWorld(there) - solid, n)) < 0.5 * reach) uv = there;
    return true;
}

// Un rayo por el aire contra la profundidad de la escena. a = 1 si lo encontro
// (o si es cielo y se ve en pantalla).
vec4 traceAir(vec3 origin, vec3 direction, int steps, float jitter) {
    float at = 0.0;
    float step_size = max(0.02, 0.012 * depthOf(origin));
    vec3 before = origin;
    vec2 uv = vec2(-1.0);
    bool on_screen = false;
    float depth = 0.0;
    for (int k = 0; k < steps; ++k) {
        float reach = k == 0 ? step_size * (0.4 + 0.6 * jitter) : step_size;
        at += reach;
        vec3 p = origin + direction * at;
        on_screen = toScreen(p, uv);
        if (!on_screen) return vec4(0.0);
        depth = sceneDepth(uv);
        float gap = depthOf(p) - viewDepth(depth);
        if (depth < 1.0 && gap > 0.0 && gap < reach * 1.5 + 0.02) {
            float off;
            vec2 hit = refineHit(before, p, off);
            if (off < 0.12 * reach + 0.003) return vec4(sceneColor(hit), 1.0);
        }
        before = p;
        step_size *= 1.42;
    }
    // Muy lejos y sin chocar: si alli se ve el cielo, es ese.
    return on_screen && depth >= 1.0 ? vec4(sceneColor(uv), 1.0) : vec4(0.0);
}

float sunShadow(vec3 world, float view_depth) {
    int cascade = kShadowCascadeCount - 1;
    for (int i = 0; i < kShadowCascadeCount; ++i) {
        if (view_depth < shadows.split_distances[i]) {
            cascade = i;
            break;
        }
    }
    vec4 clip = shadows.light_view_projection[cascade] * vec4(world, 1.0);
    vec3 projected = clip.xyz / clip.w;
    vec2 uv = projected.xy * 0.5 + 0.5;
    float lit = 1.0;
    if (projected.z <= 1.0 && projected.z >= 0.0 && all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)))) {
        lit = texture(shadow_map, vec4(uv, float(cascade), projected.z - 0.0015));
    }
    return mix(1.0, withFarSunShadow(lit, view_depth, world), shadows.params.y);
}

float distributionGgx(float n_dot_h, float alpha) {
    float alpha2 = alpha * alpha;
    float d = n_dot_h * n_dot_h * (alpha2 - 1.0) + 1.0;
    return alpha2 / (kPi * d * d);
}
float visibilitySmith(float n_dot_v, float n_dot_l, float alpha) {
    float alpha2 = alpha * alpha;
    float v = n_dot_l * sqrt(n_dot_v * n_dot_v * (1.0 - alpha2) + alpha2);
    float l = n_dot_v * sqrt(n_dot_l * n_dot_l * (1.0 - alpha2) + alpha2);
    return 0.5 / max(v + l, 1.0e-5);
}
// Brillo de una luz de radiancia `radiance` (en las unidades del motor: ya
// divididas por pi).
vec3 glint(vec3 radiance, vec3 to_light, vec3 normal, vec3 view, float alpha, float eta) {
    float n_dot_l = dot(normal, to_light);
    if (n_dot_l <= 0.0) return vec3(0.0);
    vec3 halfway = normalize(view + to_light);
    float n_dot_v = max(dot(normal, view), 1.0e-3);
    float f = fresnelDielectric(dot(view, halfway), eta);
    float s = distributionGgx(max(dot(normal, halfway), 0.0), alpha) * visibilitySmith(n_dot_v, n_dot_l, alpha) * f * kPi;
    return radiance * n_dot_l * min(s, 400.0);
}

float phaseRelative(float cosine, float g) {  // 1 = igual hacia todos lados
    float d = 1.0 + g * g - 2.0 * g * cosine;
    return (1.0 - g * g) / max(d * sqrt(d), 1.0e-3);
}

// Lo que dispersa y absorbe el liquido en un punto.
struct Medium {
    vec3 absorb;   // 1/m
    vec3 color;    // lo que devuelve
    float cloudy;  // 1/m
};
Medium mediumAt(vec3 world, FluidMaterialGpu fallback) {
    Medium m;
    m.absorb = fallback.absorb_visc.rgb;
    m.color = fallback.scatter_cohes.rgb;
    m.cloudy = fallback.optics.y;
    if ((ff.volume.w & 2) != 0) {
        vec3 uvw = volumeUvw(world);
        vec4 a = textureLod(fluid_absorb, uvw, 0.0);
        if (a.a > 0.02) {
            vec4 c = textureLod(fluid_cloudy, uvw, 0.0);
            m.absorb = decodeCoefficient(a.rgb / a.a);
            m.color = c.rgb / a.a;
            m.cloudy = decodeCoefficient(c.a / a.a);
        }
    }
    return m;
}

// Lava: temperatura de la superficie (0 = costra fria, 1 = recien salida). La costra son placas que viajan con ella (dos fases,
// como los rizos), con grietas vivas entre medias; donde corre o esta suelta no le da tiempo a formarse.
float lavaPlates(vec3 p) {
    vec3 cell = floor(p);
    float first = 9.0;
    float second = 9.0;
    for (int k = 0; k < 27; ++k) {
        vec3 c = cell + vec3(k % 3, (k / 3) % 3, k / 9) - 1.0;
        vec3 at = c + 0.15 + 0.7 * vec3(fluidHash3(ivec3(c)), fluidHash3(ivec3(c) + ivec3(57, 11, 3)), fluidHash3(ivec3(c) + ivec3(5, 71, 29)));
        float d = distance(at, p);
        if (d < first) {
            second = first;
            first = d;
        } else if (d < second) {
            second = d;
        }
    }
    return second - first;  // 0 en la grieta
}
float lavaHeat(vec3 world, vec3 velocity, float crust, float bulk) {
    const float period = 2.4;
    float t = ff.camera.w / period;
    float heat = 0.0;
    for (int k = 0; k < 2; ++k) {
        float f = fract(t + 0.5 * float(k));
        vec3 p = (world - velocity * (f - 0.5) * period) * 11.0 + 31.7 * float(k);
        p += (vec3(fluidNoise3(p * 0.7), fluidNoise3(p * 0.7 + 19.0), fluidNoise3(p * 0.7 + 47.0)) - 0.5) * 1.3;
        float gap = lavaPlates(p);
        float grain = fluidNoise3(p * 4.0) * 0.6 + fluidNoise3(p * 9.0) * 0.4;
        float crack = exp(-gap * 13.0) + 0.30 * exp(-gap * 3.5) * grain + 0.10 * grain * grain;
        heat += crack * (1.0 - abs(2.0 * f - 1.0));
    }
    float running = max(smoothstep(0.15, 1.2, length(velocity)), 1.0 - smoothstep(0.2, 0.6, bulk));
    return clamp(mix(heat, 0.62 + 0.25 * heat, clamp(running + 1.0 - crust * 1.45, 0.0, 1.0)), 0.0, 1.0);
}

// Rizos: gradiente de ruido que viaja con el liquido (dos fases que se funden,
// como un flow map), en el plano de la superficie.
vec3 ripples(vec3 world, vec3 velocity, float size) {
    const float period = 0.5;
    float t = ff.camera.w / period;
    float a = fract(t);
    float b = fract(t + 0.5);
    float wa = 1.0 - abs(2.0 * a - 1.0);
    vec3 pa = (world - velocity * (a - 0.5) * period) / size + vec3(17.3, 9.1, 4.7) * floor(t);
    vec3 pb = (world - velocity * (b - 0.5) * period) / size + vec3(5.9, 23.7, 11.3) * floor(t + 0.5) + 40.0;
    vec3 slope = (fluidNoiseSlope(pa).yzw + 0.5 * fluidNoiseSlope(pa * 2.17 + 3.1).yzw) * wa +
                 (fluidNoiseSlope(pb).yzw + 0.5 * fluidNoiseSlope(pb * 2.17 + 3.1).yzw) * (1.0 - wa);
    return slope / sqrt(wa * wa + (1.0 - wa) * (1.0 - wa));
}

const int kSteps = 40;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float front = texelFetch(fluid_front, pixel, 0).r;
    uint id = texelFetch(fluid_material, pixel, 0).r;
    if (id == 0u) discard;
    vec4 n4 = texelFetch(fluid_normal, pixel, 0);
    if (n4.w < 1.0e-3) discard;
    vec4 shape = texelFetch(fluid_shape, pixel, 0) / n4.w;
    vec4 moving = texelFetch(fluid_moving, pixel, 0) / n4.w;

    g_forward = -vec3(ff.view[0][2], ff.view[1][2], ff.view[2][2]);
    vec2 uv = gl_FragCoord.xy * ff.viewport.zw;
    vec4 far_view = ff.inverse_projection * vec4(uv * 2.0 - 1.0, 0.5, 1.0);
    vec3 view_ray = normalize(mat3(ff.inverse_view) * (far_view.xyz / far_view.w));
    float z = viewDepth(front) + shape.x;
    vec3 world = ff.camera.xyz + view_ray * (z / max(dot(view_ray, g_forward), 1.0e-3));
    vec3 view = -view_ray;
    float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));

    FluidMaterialGpu material = ff.materials[min(id - 1u, kFluidMaterials - 1u)];
    float bulk = shape.w;
    float roundness = shape.z;
    vec3 velocity = moving.xyz;
    float speed = length(velocity);
    float voxel = fw.origin.w;

    vec3 smooth_normal = normalize(n4.xyz);
    vec3 normal = smooth_normal;
    // Rizos: con movimiento; en calma, un espejo. Los espesos no los tienen.
    float lively = (1.0 - smoothstep(0.05, 0.4, material.absorb_visc.a)) * smoothstep(0.05, 1.6, speed) * mix(0.4, 1.0, bulk);
    float footprint = z * ff.viewport.w * 2.0 / abs(ff.projection[1][1]);  // m por pixel
    if (lively > 0.01) {
        float size = ff.kernel.z * 1.6;
        float visible = smoothstep(0.7, 0.2, footprint / size);
        vec3 slope = ripples(world, velocity, size);
        slope -= normal * dot(normal, slope);
        normal = normalize(normal - slope * 0.085 * lively * visible);
    }
    float n_dot_v = dot(normal, view);
    if (n_dot_v < 0.03) {
        // Una normal que mira hacia otro lado (silueta): de canto.
        normal = normalize(normal + view * (0.03 - n_dot_v));
        n_dot_v = 0.03;
    }

    float ior = max(material.optics.x, 1.01);
    float roughness = clamp(material.params.y, 0.02, 1.0);

    // --- Luz ---
    vec3 to_sun = normalize(-lights.sun_direction_intensity.xyz);
    vec3 sun_radiance = toLinear(lights.sun_color_ambient.rgb) * lights.sun_direction_intensity.w;
    if (dot(sun_radiance, sun_radiance) > 0.0) sun_radiance *= sunShadow(world + smooth_normal * ff.kernel.z * 0.5, z);
    vec3 ambient = textureLod(environment_map, smooth_normal, 5.0).rgb;
    float phase = phaseRelative(dot(-view, to_sun), material.optics.z);
    float n_dot_l = max(dot(normal, to_sun), 0.0);

    // --- Reflejo ---
    float fresnel = fresnelDielectric(n_dot_v, ior);
    vec3 mirrored = reflect(-view, normal);
    float lod = roughness * 5.0;
    vec3 reflection = surroundings(normalize(vec3(mirrored.x, max(mirrored.y, 0.01), mirrored.z)), lod);
    if (fresnel > 0.025 && roughness < 0.45) {
        vec4 traced = traceAir(world + smooth_normal * 0.01, mirrored, 16, noise);
        reflection = mix(reflection, traced.rgb, traced.a * smoothstep(0.45, 0.25, roughness));
    }

    // --- A traves ---
    vec3 bent = refract(-view, normal, 1.0 / ior);
    if (dot(bent, bent) < 1.0e-6) bent = -view;
    vec3 direction = normalize(mix(-view, bent, clamp(ff.look.w, 0.0, 1.0)));
    vec3 at = world;
    vec3 optical = vec3(0.0);  // absorcion acumulada
    vec3 glow = vec3(0.0);     // luz dispersada hacia el ojo
    float passed = 1.0;        // lo que queda tras cada cara
    vec3 behind = vec3(0.0);
    bool found = false;
    bool inside = bulk > 0.35;
    float thickness_scale = ff.look.z;
    Medium medium = mediumAt(world - smooth_normal * voxel, material);
    float air = clamp(moving.w, 0.0, 1.0) * material.params.x * step(material.params.w, 0.0);

    // Las burbujas van en jirones que viajan con el liquido, no en una niebla pareja.
    float froth = 1.0;
    if (air > 0.02) {
        vec3 p = world / (voxel * 2.6);
        float n = fluidNoise3(p) * 0.55 + fluidNoise3(p * 2.3 + 5.1) * 0.30 + fluidNoise3(p * 5.1 + 9.7) * 0.15;
        froth = smoothstep(0.62 - 0.45 * air, 0.80 - 0.30 * air, n) * 1.6 + 0.04;
    }
    // Dispersion en un tramo de `metres` de liquido lleno.
    #define SCATTER_SEGMENT(metres, sun_metres, sky_metres, air_amount, facing) { \
        float bubbles = (air_amount) * (air_amount) * 38.0 * froth; \
        float out_scatter = medium.cloudy + bubbles; \
        vec3 total = medium.absorb + out_scatter; \
        vec3 arriving = exp(-optical); \
        vec3 kept = exp(-total * (metres)); \
        vec3 body = mix(medium.color, vec3(0.92), bubbles / max(out_scatter, 1.0e-4)); \
        vec3 soft = medium.absorb * 0.6 + out_scatter * 0.28; \
        vec3 lit = sun_radiance * (facing) * exp(-soft * max((sun_metres) - skin, 0.0)) + ambient * exp(-soft * max((sky_metres) - skin, 0.0)); \
        glow += arriving * (1.0 - kept) * (out_scatter / max(total, vec3(1.0e-4))) * body * lit * passed * (1.0 - fresnel); \
        optical += total * (metres); \
    }
    float dense = 1.0 - exp(-medium.cloudy * voxel * 1.5);
    // En lo turbio la luz que vuelve rebota en el primer milimetro: la del voxel de la superficie no cuenta como tapada.
    float skin = dense * voxel * 1.6;
    float facing_sun = mix(0.35 + 0.35 * phase, n_dot_l * 0.92 + 0.08, dense);

    if (!inside) {
        // Lamina, hilo o gota: mas fina que un voxel. La segunda cara de una
        // gota sale de su redondez; la de una lamina es paralela.
        float chord = max(shape.y, 0.1 * ff.kernel.y);
        float cos_inside = max(-dot(direction, normal), 0.05);
        float metres = mix(min(chord, 2.0 * ff.kernel.y / cos_inside), chord, roundness) * 0.9 * thickness_scale;
        SCATTER_SEGMENT(metres, 0.5 * metres, 0.5 * metres, air, facing_sun)
        vec3 second = normalize(mix(-normal, normal + 2.0 * cos_inside * direction, roundness));
        vec3 leaving = refract(direction, -second, mix(1.0, ior, clamp(ff.look.w, 0.0, 1.0)));
        at += direction * chord;
        if (dot(leaving, leaving) > 1.0e-6) {
            passed *= 1.0 - fresnelDielectric(dot(direction, second), 1.0 / ior);
            direction = normalize(leaving);
        }
    }

    float before = inside ? 0.6 : 0.0;
    vec3 box_low = fw.origin.xyz + vec3(fw.box_min.xyz) * voxel;
    vec3 box_high = fw.origin.xyz + vec3(fw.box_max.xyz + 1) * voxel;
    float stride = voxel * (inside ? 0.8 : 1.6);
    int faces = 0;
    if (!inside) at += direction * voxel * 1.2;
    for (int k = 0; k < kSteps; ++k) {
        vec3 next = at + direction * stride;
        if (!inside && (any(lessThan(next, box_low)) || any(greaterThan(next, box_high)))) break;
        if (max(optical.r, max(optical.g, optical.b)) > 7.0 && min(optical.r, min(optical.g, optical.b)) > 5.0) {
            found = true;  // ya no se ve nada detras
            break;
        }
        // La escena.
        vec2 there;
        if (!toScreen(next, there)) break;
        float depth = sceneDepth(there);
        float gap = depthOf(next) - viewDepth(depth);
        bool struck = depth < 1.0 && gap > 0.0 && gap < stride * 1.7 + 0.015;
        vec4 field = textureLod(fluid_field, volumeUvw(next), 0.0);
        float density = min(field.x, 1.0);
        float metres = (inside ? max(0.5 * (min(before, 1.0) + density), 0.75) : 0.5 * (before + density)) * stride * thickness_scale;
        if (struck) metres *= clamp(1.0 - gap / stride, 0.0, 1.0);
        if (metres > 1.0e-5) {
            if ((ff.volume.w & 2) != 0 && (k & 3) == 3) medium = mediumAt(next, material);
            SCATTER_SEGMENT(metres, field.w, field.z, field.y * material.params.x * step(material.params.w, 0.0), facing_sun)
        }
        if (struck) {
            float off;
            there = refineHit(at, next, off);
            if (off < 0.12 * stride + 0.002) {
                behind = sceneColor(there);
                found = true;
                break;
            }
        }
        bool now_inside = density >= kSurface;
        // (Los dos primeros pasos no cuentan como salida: rozan la superficie.)
        if (now_inside != inside && faces < 4 && !(inside && faces == 0 && k < 2)) {
            float t = clamp((before - kSurface) / (abs(before - density) < 1.0e-4 ? 1.0e-4 : before - density), 0.0, 1.0);
            vec3 crossing = mix(at, next, t);
            if (inside) {
                // El suelo (o lo que toca): el liquido llega hasta el.
                vec2 crossing_uv;
                float rest;
                if (touchesSolid(crossing, direction, 1.6 * voxel, crossing_uv, rest)) {
                    optical += (medium.absorb + medium.cloudy) * rest * thickness_scale;
                    behind = sceneColor(crossing_uv);
                    found = true;
                    break;
                }
            }
            vec3 outward = fieldSlope(crossing);
            if (dot(outward, outward) > 1.0e-6) {
                outward = normalize(outward);
                ++faces;
                if (inside) {
                    float cosine = max(dot(direction, outward), 0.0);
                    float turned_back = fresnelDielectric(cosine, 1.0 / ior);
                    vec3 leaving = refract(direction, -outward, ior);
                    if (turned_back > 0.98 || dot(leaving, leaving) < 1.0e-6) {
                        direction = reflect(direction, outward);
                        at = crossing + direction * voxel * 0.35;
                        before = kSurface + 0.05;
                        continue;
                    }
                    passed *= 1.0 - turned_back;
                    direction = normalize(leaving);
                    inside = false;
                } else {
                    float cosine = max(-dot(direction, outward), 0.0);
                    float mirror = fresnelDielectric(cosine, ior);
                    vec3 bounced = reflect(direction, outward);
                    glow += exp(-optical) * passed * (1.0 - fresnel) * mirror * surroundings(vec3(bounced.x, max(bounced.y, 0.01), bounced.z), 1.0);
                    passed *= 1.0 - mirror;
                    direction = normalize(refract(direction, outward, 1.0 / ior));
                    inside = true;
                }
                at = crossing + direction * voxel * 0.25;
                before = inside ? 0.6 : 0.4;
                stride = voxel * (inside ? 0.8 : 1.3);
                continue;
            }
        }
        at = next;
        before = density;
        stride *= inside ? 1.045 : 1.06;
    }
    if (!found) {
        vec4 traced = traceAir(at, direction, 16, noise);
        // Sin nada en pantalla: poco desviado, lo que hay detras del pixel; si
        // no, el entorno.
        vec3 instead = mix(surroundings(direction, 0.0), sceneColor(uv), smoothstep(0.72, 0.95, dot(direction, -view)));
        behind = mix(instead, traced.rgb, traced.a);
    }
    vec3 color = behind * exp(-optical) * passed * (1.0 - fresnel) + glow + reflection * fresnel;

    // --- Brillos ---
    // Los rizos y las curvas que no caben en un pixel ensanchan el brillo.
    vec3 dx = dFdx(normal);
    vec3 dy = dFdy(normal);
    float spread = min(0.25 * (dot(dx, dx) + dot(dy, dy)), 0.12);
    float alpha = sqrt(clamp(roughness * roughness * roughness * roughness + spread, 0.00012, 1.0));
    color += glint(sun_radiance, to_sun, normal, view, alpha, ior);
    int point_count = min(lights.counts.x, 32);
    for (int i = 0; i < point_count; ++i) {
        vec3 to_light = lights.points[i].position_range.xyz - world;
        float reach = length(to_light);
        if (reach > lights.points[i].position_range.w) continue;
        color += glint(lights.points[i].color_intensity.rgb * lights.points[i].color_intensity.a *
                           clusterAttenuation(reach, lights.points[i].position_range.w),
                       to_light / max(reach, 1.0e-4), normal, view, max(alpha, 0.04), ior);
    }
    int spot_count = min(lights.counts.y, 8);
    for (int i = 0; i < spot_count; ++i) {
        vec3 to_light = lights.spots[i].position_range.xyz - world;
        float reach = length(to_light);
        if (reach > lights.spots[i].position_range.w) continue;
        vec3 l = to_light / max(reach, 1.0e-4);
        float cone = clamp((dot(-l, normalize(lights.spots[i].direction_intensity.xyz)) - lights.spots[i].outer_shadow.x) /
                               max(lights.spots[i].color_inner.a - lights.spots[i].outer_shadow.x, 1.0e-4), 0.0, 1.0);
        if (cone <= 0.0) continue;
        color += glint(lights.spots[i].color_inner.rgb * lights.spots[i].direction_intensity.w * cone * cone *
                           clusterAttenuation(reach, lights.spots[i].position_range.w),
                       l, normal, view, max(alpha, 0.04), ior);
    }
    uvec2 range = clusterRange(gl_FragCoord.xy, world);
    for (uint k = 0u; k < range.y; ++k) {
        vec3 l;
        float reach;
        vec3 radiance;
        if (!clusterLightIncoming(cluster_lights[cluster_items[range.x + k]], world, l, reach, radiance)) continue;
        color += glint(radiance, l, normal, view, max(alpha, 0.04), ior);
    }

    // --- Emision ---
    vec3 emission = material.emission_vort.rgb;
    if (dot(emission, emission) > 0.0) {
        float crust = material.params.w;
        if (crust > 0.001) {
            // Cuerpo negro: del rojo oscuro al naranja y al amarillo segun se calienta.
            float heat = lavaHeat(world, velocity, crust, bulk);
            float h2 = heat * heat;
            vec3 hot = emission * vec3(1.0, 0.35 + 1.0 * heat, 0.2 + 1.6 * h2) * h2 * 0.75;
            color = color * (1.0 - 0.85 * smoothstep(0.15, 0.6, heat)) + hot;
        } else {
            color += emission * (1.0 - exp(-optical.g));
        }
    }

    color = fogTransparentAt(max(color, vec3(0.0)), 1.0, world);
    // (El alfa es la mascara reactiva del TAA y los escaladores: con el vector
    // de movimiento bien puesto, basta con poca.)
    out_color = vec4(min(color, vec3(200.0)), mix(0.18, 0.5, smoothstep(1.0, 6.0, speed) * (1.0 - bulk)));

    vec4 now_clip = ff.motion_view_projection * vec4(world, 1.0);
    vec4 old_clip = ff.previous_view_projection * vec4(world - velocity * ff.sun.w, 1.0);
    out_velocity = now_clip.w > 1.0e-4 && old_clip.w > 1.0e-4
                       ? clamp((now_clip.xy / now_clip.w - old_clip.xy / old_clip.w) * 0.5, vec2(-1.0), vec2(1.0))
                       : vec2(0.0);
}
