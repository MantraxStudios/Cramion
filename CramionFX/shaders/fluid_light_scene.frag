#version 450
#extension GL_GOOGLE_include_directive : require

// Liquidos realistas: la sombra coloreada y las causticas sobre la escena ya
// iluminada (multiplica la imagen HDR). De la luz de cada punto, la del sol
// pasa a ser la que cruza el liquido y la del cielo se atenua por lo que hay
// encima; el resto (luces locales) no cambia.

#include "fluid_surface_common.glsl"

layout(set = 0, binding = 33) uniform sampler2D caustic_map;
layout(set = 0, binding = 34) uniform sampler2D g_albedo;
layout(set = 0, binding = 35) uniform sampler2D g_normal;

layout(set = 1, binding = 1) uniform LightBuffer {
    vec4 sun_direction_intensity;
    vec4 sun_color_ambient;
} lights;
const int kShadowCascadeCount = 4;
layout(set = 1, binding = 2) uniform ShadowBuffer {
    mat4 light_view_projection[kShadowCascadeCount];
    vec4 split_distances;
    vec4 texel_world_sizes;
    vec4 params;
} shadows;
layout(set = 1, binding = 3) uniform sampler2DArrayShadow shadow_map;
layout(set = 1, binding = 4) uniform sampler2D g_depth;
layout(set = 1, binding = 6) uniform samplerCube environment_map;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_factor;

vec3 octDecode(vec2 e) {
    vec3 n = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

float viewDepth(float depth) {
    return (ff.projection[3][2] - depth * ff.projection[3][3]) / (ff.projection[2][2] - depth * ff.projection[2][3]);
}

float sunShadow(vec3 world, float view_depth) {
    int cascade = kShadowCascadeCount - 1;
    for (int i = 0; i < kShadowCascadeCount; ++i) {
        if (view_depth < shadows.split_distances[i]) {
            cascade = i;
            break;
        }
    }
    vec3 p = (shadows.light_view_projection[cascade] * vec4(world, 1.0)).xyz;
    vec2 uv = p.xy * 0.5 + 0.5;
    if (p.z > 1.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 1.0;
    return texture(shadow_map, vec4(uv, float(cascade), p.z - 0.0015));
}

void main() {
    float depth = texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r;
    if (depth >= 1.0) discard;
    vec2 uv = gl_FragCoord.xy * ff.viewport.zw;
    vec4 far_view = ff.inverse_projection * vec4(uv * 2.0 - 1.0, 0.5, 1.0);
    vec3 ray = mat3(ff.inverse_view) * (far_view.xyz / far_view.w);
    vec3 forward = -vec3(ff.view[0][2], ff.view[1][2], ff.view[2][2]);
    float z = viewDepth(depth);
    vec3 world = ff.camera.xyz + ray * (z / max(dot(ray, forward), 1.0e-5));

    vec3 toward = fw.light_toward.xyz;
    vec2 at = vec2(dot(fw.light_right.xyz, world) - fw.light_right.w, dot(fw.light_up.xyz, world) - fw.light_up.w) * fw.light_map.xy;
    float edge = max(abs(at.x), abs(at.y));
    float voxel = fw.origin.w;
    vec3 normal = octDecode(texelFetch(g_normal, ivec2(gl_FragCoord.xy), 0).rg);

    // La luz del cielo, por el liquido que haya encima.
    vec3 sky_kept = vec3(1.0);
    vec3 uvw = volumeUvw(world + normal * voxel * 0.7);
    if (all(greaterThan(uvw, vec3(0.0))) && all(lessThan(uvw, vec3(1.0)))) {
        vec4 field = textureLod(fluid_field, uvw, 0.0);
        if (field.x > 0.02) {
            FluidMaterialGpu only = ff.materials[uint(ff.extras.w + 0.5)];
            vec3 absorb = only.absorb_visc.rgb;
            float cloudy = only.optics.y;
            if ((ff.volume.w & 2) != 0) {
                vec4 a = textureLod(fluid_absorb, uvw, 0.0);
                if (a.a > 0.01) {
                    absorb = decodeCoefficient(a.rgb / a.a);
                    cloudy = decodeCoefficient(textureLod(fluid_cloudy, uvw, 0.0).a / a.a);
                }
            }
            sky_kept = exp(-(absorb + 0.3 * cloudy) * field.z * ff.look.z);
        }
    }

    vec3 sun_kept = vec3(1.0);
    if (edge < 1.0) {
        vec2 texel = 0.5 / vec2(textureSize(caustic_map, 0));
        vec2 c = at * 0.5 + 0.5;
        vec3 light = 0.25 * (textureLod(caustic_map, c + vec2(-texel.x, -texel.y), 0.0).rgb + textureLod(caustic_map, c + vec2(texel.x, -texel.y), 0.0).rgb +
                             textureLod(caustic_map, c + vec2(-texel.x, texel.y), 0.0).rgb + textureLod(caustic_map, c + vec2(texel.x, texel.y), 0.0).rgb);
        sun_kept = mix(light, vec3(1.0), smoothstep(0.94, 1.0, edge));
        sun_kept = mix(vec3(1.0), sun_kept, ff.extras.y);
    }
    if (all(equal(sun_kept, vec3(1.0))) && all(equal(sky_kept, vec3(1.0)))) discard;

    vec3 sun = pow(lights.sun_color_ambient.rgb, vec3(2.2)) * lights.sun_direction_intensity.w * max(dot(normal, toward), 0.0);
    if (dot(sun, sun) > 0.0) sun *= mix(1.0, sunShadow(world + normal * 0.01, z), shadows.params.y);
    vec3 ambient = textureLod(environment_map, normal, 5.0).rgb + 1.0e-4;
    out_factor = vec4((sun * sun_kept + ambient * sky_kept) / (sun + ambient), 1.0);
}
