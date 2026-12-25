#version 450
#extension GL_GOOGLE_include_directive : require

// Gotas y neblina de las olas de orilla (water_spray.vert): un punado de gotas
// redondas por cartel, blancas con la luz del sol y del cielo; la neblina, un
// velo que brilla a contraluz.

layout(set = 2, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
} camera;
layout(set = 2, binding = 1) uniform LightBuffer {
    vec4 sun_direction_intensity;
    vec4 sun_color_ambient;
    vec4 ambient_color;
} lights;
layout(set = 2, binding = 4) uniform sampler2D g_depth;
layout(set = 2, binding = 6) uniform samplerCube environment_map;

#include "water_common.glsl"

layout(location = 0) in vec2 v_corner;
layout(location = 1) in vec4 v_look;
layout(location = 2) in vec4 v_place;

layout(location = 0) out vec4 out_color;

float linearDepth(float depth) { return (camera.projection[3][2] - depth * camera.projection[3][3]) / (camera.projection[2][2] - depth * camera.projection[2][3]); }

void main() {
    float r = dot(v_corner, v_corner);
    if (r >= 1.0) discard;
    float fall = 1.0 - r;
    float cover;
    if (v_look.y > 0.5) {
        // A jirones: dos tamanos de hebra, y el borde comido por ellas (nunca una bola).
        float torn = textureLod(foam_map, v_corner * vec2(0.17, 0.09) + v_look.zw, 1.0).a * 0.62 +
                     textureLod(foam_map, v_corner * vec2(0.46, 0.27) - v_look.wz, 1.5).a * 0.38;
        cover = fall * smoothstep(0.50, 0.95, torn + 0.42 * (fall - 0.45));
    } else {
        // Las gotas: el centro de cada celda de las burbujas, las grandes en medio.
        vec2 at = v_corner * 0.105 + v_look.zw;
        float cells = 1.0 - texture(foam_map, at).g;
        float fine = 1.0 - texture(foam_map, at * 2.3 + 0.37).g;
        float some = texture(foam_map, v_corner * 0.06 + v_look.wz).a;  // (a punados: ni en filas ni repartidas)
        cover = max(smoothstep(0.88 - 0.08 * fall, 0.98, cells), 0.8 * smoothstep(0.86, 0.98, fine)) *
                smoothstep(0.0, 0.5, fall) * smoothstep(0.40, 0.70, some + 0.25 * fall);
        cover = mix(cover, 0.12 * fall * smoothstep(0.35, 0.8, some), smoothstep(0.006, 0.04, fwidth(at.x) + fwidth(at.y)));  // (a lo lejos, su media)
    }
    cover *= v_look.x;
    // Sin corte contra lo que hay detras.
    float scene = linearDepth(texelFetch(g_depth, ivec2(gl_FragCoord.xy), 0).r);
    float here = linearDepth(gl_FragCoord.z);
    cover *= clamp((scene - here) / (0.4 * v_place.w + 0.02), 0.0, 1.0);
    if (cover < 0.004) discard;

    vec3 sun = pow(lights.sun_color_ambient.rgb, vec3(2.2)) * lights.sun_direction_intensity.w;
    vec3 to_sun = normalize(-lights.sun_direction_intensity.xyz);
    vec3 looking = normalize(v_place.xyz - camera.position.xyz);
    vec3 sky = textureLod(environment_map, vec3(0.0, 1.0, 0.0), 6.0).rgb * 0.6 + textureLod(environment_map, vec3(looking.x, 0.15, looking.z), 5.0).rgb * 0.4;
    vec3 ambient = sky + pow(lights.ambient_color.rgb, vec3(2.2)) * lights.sun_color_ambient.a;
    float forward = pow(max(dot(looking, to_sun), 0.0), 6.0);
    // (el agua en el aire es blanca: la del sol bajo la tine poco, y el cielo que ve es el de todas partes)
    const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);
    sun = mix(sun, vec3(dot(sun, kLuma)), 0.35);
    ambient = mix(ambient, vec3(dot(ambient, kLuma)), 0.65);
    vec3 color = sun * clamp(to_sun.y * 2.5, 0.0, 1.0) * (0.34 + 0.9 * forward) + ambient * 0.9;
    out_color = vec4(min(color, vec3(30.0)), cover);
}
