// Los datos de la precipitacion y el mapa de lluvia (precipitation.vert y .frag).
#ifndef PRECIPITATION_COMMON_GLSL
#define PRECIPITATION_COMMON_GLSL

layout(set = 0, binding = 0) uniform Frame {
    mat4 view_projection;
    mat4 inverse_view_projection;
    mat4 rain_view_projection;
    vec4 camera;     // xyz = camara, w = segundos
    vec4 right;      // xyz = derecha de la camara, w = tan(fov / 2)
    vec4 wind;       // xyz = viento (m/s), w = metros de arriba abajo del mapa de lluvia (0 = no hay)
    vec4 drift;      // xyz = empuje acumulado del viento (m), w = alto de la imagen (px)
    vec4 amounts;    // x = lluvia, y = nieve, z = polvo, w = ancho de la imagen (px)
    vec4 light;      // rgb = luz de las gotas (HDR lineal), w = destello del rayo
    vec4 bolt_info;  // x = brillo del rayo, y = segmentos, z = altura del agua que rodea a la camara (-1e9 = ninguna)
    vec4 bolt[192];
    vec4 lamp_position[12];   // las luces locales mas cercanas: xyz, w = alcance (0 = no hay)
    vec4 lamp_color[12];      // rgb por su intensidad, w = coseno del borde de dentro
    vec4 lamp_direction[12];  // foco: hacia donde mira, w = coseno del borde de fuera (-2 = puntual)
    mat4 inverse_rain;        // del mapa de lluvia al mundo
} frame;

// Mapa de lluvia: profundidad de la escena vista desde arriba (techos).
layout(set = 0, binding = 1) uniform sampler2D rain_map;
// 1 donde llega lo que cae, 0 bajo techo o dentro del agua (`margin` en metros). El mapa se mira
// en la direccion en que cae la lluvia: con viento entra por ese lado bajo un alero.
float exposure(vec3 world, float margin) {
    if (world.y < frame.bolt_info.z) return 0.0;
    if (frame.wind.w <= 0.0) return 1.0;
    vec3 r = (frame.rain_view_projection * vec4(world, 1.0)).xyz;
    vec2 uv = r.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 1.0;
    float above = textureLod(rain_map, uv, 0.0).r;
    return (min(r.z, 1.0) - above) * frame.wind.w > margin ? 0.0 : 1.0;
}

#endif
