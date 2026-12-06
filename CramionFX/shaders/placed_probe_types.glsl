// Sondas de reflexion colocadas (GpuPlacedProbe, ReflectionProbeSet.h): las
// kMaxPlacedProbes mas cercanas a la camara, en orden de prioridad. Van al
// final de GpuLights (placed_info, placed[]); lo incluyen lighting_body.glsl,
// glass.frag y water.frag antes de declarar su bloque de luces.
#ifndef CRAMION_PLACED_PROBE_TYPES
#define CRAMION_PLACED_PROBE_TYPES
const int kMaxPlacedProbes = 8;
struct PlacedProbeGpu {
    vec4 center_intensity;   // xyz = donde se horneo, w = intensidad
    vec4 box_min_blend;      // xyz = esquina menor de la caja, w = fundido (m)
    vec4 box_max_priority;   // xyz = esquina mayor, w = prioridad
    vec4 params;             // x = capa del array de cubos, y = 1 proyeccion de caja
};
#endif
