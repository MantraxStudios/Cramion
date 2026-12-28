// Liquidos realistas (FluidSurface): lo que comparten sus shaders. MISMO orden
// que FluidFrameGpu y FluidWindowGpu en FluidSurface.cpp.
//
// La superficie sale de dos sitios que casan entre si:
//   - un VOLUMEN de densidad (3D, un voxel por separacion de particula) hecho
//     con las particulas: donde hay cuerpo, la superficie es su isosuperficie
//     (lisa: no se ven las bolas) y por dentro da el grosor de verdad, la
//     segunda cara, la luz que llega a cada punto y el color de la mezcla;
//   - una ELIPSE por particula cerca de la superficie, orientada con sus
//     vecinas (nucleos anisotropos de Yu y Turk, 2013): las laminas, los hilos
//     y las gotas, que son mas finas que un voxel.

#include "fluid_common.glsl"

layout(std140, set = 0, binding = 0) uniform FluidFrame {
    mat4 view;
    mat4 projection;                // con el jitter de la escena
    mat4 inverse_projection;
    mat4 inverse_view;
    mat4 view_projection;           // con jitter
    mat4 motion_view_projection;    // sin jitter, este frame
    mat4 previous_view_projection;  // sin jitter, el anterior
    vec4 viewport;                  // xy tamano, zw 1 / tamano
    vec4 camera;                    // xyz posicion, w segundos del liquido
    vec4 kernel;                    // x h, y radio de particula, z separacion (2 radios), w 1 / h
    ivec4 grid;                     // xyz celdas de la simulacion
    vec4 domain_min;                // xyz, w paredes solidas (0/1)
    vec4 domain_max;                // xyz, w segundos aun sin simular (se adelantan las particulas)
    vec4 look;                      // x tamano, y suavizado, z grosor, w refraccion
    vec4 sun;                       // xyz hacia el sol, w segundos del frame
    ivec4 volume;                   // xyz voxeles, w bits: 1 el volumen cubre el dominio, 2 varios liquidos
    vec4 extras;                    // x espuma, y causticas (0..1), z s que tarda en secarse, w liquido si solo hay uno
    vec4 wet;                       // xyz celdas de lo mojado (en el dominio), w su lado (m)
    FluidMaterialGpu materials[kFluidMaterials];
} ff;

struct FluidWindow {
    vec4 origin;          // xyz esquina del volumen, w lado del voxel (m)
    vec4 scale;           // xyz 1 / tamano del volumen, w 1 / voxel
    ivec4 box_min;        // voxeles con liquido, este frame
    ivec4 box_max;
    ivec4 work_min;       // los que hay que rehacer: los de este frame y los del anterior
    ivec4 work_max;
    ivec4 bounds_min;     // caja del liquido en mm (acumulador)
    ivec4 bounds_max;
    uvec4 draw;           // dibujo indirecto: x = 6 por elipse
    uvec4 groups;         // dispatch indirecto del volumen
    vec4 light_right;     // vista del sol: xyz eje, w centro
    vec4 light_up;
    vec4 light_toward;    // xyz hacia el sol, w altura de donde salen los rayos
    vec4 light_map;       // xy 1 / medio lado, zw medio lado (m)
    uvec4 drops;          // dibujo indirecto del rocio: x = 6 por gota
};

// Gotas con que se dibuja una particula suelta (fluid_drops.vert).
const uint kDropsPerParticle = 14u;

#ifndef FLUID_WINDOW_ACCESS
#define FLUID_WINDOW_ACCESS readonly
#endif
layout(std430, set = 0, binding = 7) FLUID_WINDOW_ACCESS buffer FluidWindowBuffer { FluidWindow fw; };

// --- Volumen ---
// field:  x densidad (1 = lleno), y aire atrapado (0..1), z m de liquido hasta
//         el cielo, w m de liquido hacia el sol
// absorb: rgb absorcion (codificada), a temperatura (lava)
// cloudy: rgb color difuso, a turbidez (codificada)
// motion: xyz velocidad (m/s) * densidad, w densidad (sin alisar)
layout(set = 0, binding = 18) uniform sampler3D fluid_field;
layout(set = 0, binding = 19) uniform sampler3D fluid_absorb;
layout(set = 0, binding = 20) uniform sampler3D fluid_cloudy;
layout(set = 0, binding = 21) uniform sampler3D fluid_motion;

// Vista del sol: la profundidad 0..1 de lo que mide el dominio de punta a punta.
float lightDepthScale() { return 1.0 / (length(ff.domain_max.xyz - ff.domain_min.xyz) + 16.0 * fw.origin.w); }

// Densidad de la superficie.
const float kSurface = 0.5;

// Los coeficientes (1/m) van de 0.02 (agua) a 200 (lava): en escala
// logaritmica caben y se mezclan bien.
const float kCoefficientRange = 15.0;  // log2(1 + 100 * 327)
float encodeCoefficient(float v) { return log2(1.0 + max(v, 0.0) * 100.0) / kCoefficientRange; }
vec3 encodeCoefficient(vec3 v) { return log2(1.0 + max(v, vec3(0.0)) * 100.0) / kCoefficientRange; }
float decodeCoefficient(float v) { return (exp2(v * kCoefficientRange) - 1.0) * 0.01; }
vec3 decodeCoefficient(vec3 v) { return (exp2(v * kCoefficientRange) - 1.0) * 0.01; }

vec3 volumeUvw(vec3 world) { return (world - fw.origin.xyz) * fw.scale.xyz; }

float fieldDensity(vec3 world) { return textureLod(fluid_field, volumeUvw(world), 0.0).x; }

// Hacia donde baja la densidad (hacia fuera), sin normalizar: por voxel.
vec3 fieldSlope(vec3 world) {
    vec3 uvw = volumeUvw(world);
    vec3 e = fw.scale.xyz * fw.origin.w;
    return vec3(textureLod(fluid_field, uvw - vec3(e.x, 0.0, 0.0), 0.0).x - textureLod(fluid_field, uvw + vec3(e.x, 0.0, 0.0), 0.0).x,
                textureLod(fluid_field, uvw - vec3(0.0, e.y, 0.0), 0.0).x - textureLod(fluid_field, uvw + vec3(0.0, e.y, 0.0), 0.0).x,
                textureLod(fluid_field, uvw - vec3(0.0, 0.0, e.z), 0.0).x - textureLod(fluid_field, uvw + vec3(0.0, 0.0, e.z), 0.0).x) * 0.5;
}

// Pesos del B-spline cubico y de su derivada, agrupados de dos en dos para
// leerlos con el filtro lineal (GPU Gems 2, cap. 20).
void splineAxis(float f, out vec2 weight, out vec2 offset, out vec2 slope_weight, out vec2 slope_offset) {
    float f2 = f * f;
    float f3 = f2 * f;
    float w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
    float w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;
    float w2 = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;
    float w3 = f3 / 6.0;
    weight = vec2(w0 + w1, w2 + w3);
    offset = vec2(w1 / weight.x - 1.0, w3 / weight.y + 1.0);
    // Derivada: dos cajas con peso -1 y +1 a un voxel una de otra.
    float d0 = -0.5 * (1.0 - f) * (1.0 - f);
    float d1 = 0.5 * (3.0 * f2 - 4.0 * f);
    float d2 = 0.5 * (-3.0 * f2 + 2.0 * f + 1.0);
    float d3 = 0.5 * f2;
    slope_weight = vec2(d0 + d1, d2 + d3);
    slope_offset = vec2(d1 / min(slope_weight.x, -1e-5) - 1.0, d3 / max(slope_weight.y, 1e-5) + 1.0);
}

float splineTaps(vec3 base, vec3 texel, vec2 wx, vec2 ox, vec2 wy, vec2 oy, vec2 wz, vec2 oz) {
    float sum = 0.0;
    for (int k = 0; k < 8; ++k) {
        ivec3 c = ivec3(k & 1, (k >> 1) & 1, k >> 2);
        float w = wx[c.x] * wy[c.y] * wz[c.z];
        vec3 p = base + vec3(ox[c.x], oy[c.y], oz[c.z]);
        sum += w * textureLod(fluid_field, p * texel, 0.0).x;
    }
    return sum;
}

// Densidad (w) y hacia donde baja (xyz, por voxel) con el B-spline tricubico:
// sin las aristas del filtro lineal (se verian en los reflejos y las causticas).
vec4 fieldSpline(vec3 world) {
    vec3 texel = 1.0 / vec3(ff.volume.xyz);
    vec3 grid = volumeUvw(world) * vec3(ff.volume.xyz) - 0.5;
    vec3 cell = floor(grid);
    vec3 f = grid - cell;
    vec3 base = cell + 0.5;
    vec2 wx, ox, dx, px, wy, oy, dy, py, wz, oz, dz, pz;
    splineAxis(f.x, wx, ox, dx, px);
    splineAxis(f.y, wy, oy, dy, py);
    splineAxis(f.z, wz, oz, dz, pz);
    return vec4(-splineTaps(base, texel, dx, px, wy, oy, wz, oz), -splineTaps(base, texel, wx, ox, dy, py, wz, oz),
                -splineTaps(base, texel, wx, ox, wy, oy, dz, pz), splineTaps(base, texel, wx, ox, wy, oy, wz, oz));
}

// --- Optica ---
// Reflexion de un dielectrico sin polarizar; eta = n de detras / n de delante.
// 1 = reflexion total.
float fresnelDielectric(float cosine, float eta) {
    float c = clamp(cosine, 0.0, 1.0);
    float s2 = (1.0 - c * c) / (eta * eta);
    if (s2 >= 1.0) return 1.0;
    float t = sqrt(1.0 - s2);
    float rs = (c - eta * t) / (c + eta * t);
    float rp = (eta * c - t) / (eta * c + t);
    return 0.5 * (rs * rs + rp * rp);
}

// --- Rizos: ondas mas finas que las particulas, que viajan con el liquido ---
// Ruido de valor con su gradiente analitico (yzw).
vec4 fluidNoiseSlope(vec3 p) {
    vec3 cell = floor(p);
    ivec3 i = ivec3(cell);
    vec3 f = p - cell;
    vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec3 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    float a = fluidHash3(i);
    float b = fluidHash3(i + ivec3(1, 0, 0));
    float c = fluidHash3(i + ivec3(0, 1, 0));
    float d = fluidHash3(i + ivec3(1, 1, 0));
    float e = fluidHash3(i + ivec3(0, 0, 1));
    float g = fluidHash3(i + ivec3(1, 0, 1));
    float h = fluidHash3(i + ivec3(0, 1, 1));
    float k = fluidHash3(i + ivec3(1, 1, 1));
    float k1 = b - a, k2 = c - a, k3 = e - a;
    float k4 = a - b - c + d, k5 = a - c - e + h, k6 = a - b - e + g;
    float k7 = -a + b + c - d + e - g - h + k;
    float value = a + k1 * u.x + k2 * u.y + k3 * u.z + k4 * u.x * u.y + k5 * u.y * u.z + k6 * u.z * u.x + k7 * u.x * u.y * u.z;
    vec3 slope = du * vec3(k1 + k4 * u.y + k6 * u.z + k7 * u.y * u.z, k2 + k5 * u.z + k4 * u.x + k7 * u.z * u.x,
                           k3 + k6 * u.x + k5 * u.y + k7 * u.x * u.y);
    return vec4(value, slope);
}
