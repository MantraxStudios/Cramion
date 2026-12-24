#version 450

// El agua desde arriba (VulkanRendererWaterMap.cpp): por cada texel, lo que
// corta el nivel del agua y lo que hay justo debajo, con una sola pasada sin
// profundidad y mezcla (rgb suma, a maximo):
//   r = caras hacia arriba menos caras hacia abajo POR ENCIMA del nivel: 0 = al
//       aire libre o bajo un puente, 1 = dentro de algo solido.
//   g = caras hacia abajo por debajo del nivel (algo que flota: una barca).
//   a = altura sobre el nivel de la primera superficie de debajo (negativa).
// Lo que puede ser una barca (corta la superficie: WaterHull) escribe otra cosa:
//   b = lo que tiene de grueso por debajo de su nivel: un casco, unos centimetros.
//   a = 8 menos la altura de lo mas bajo que tiene ahi: por donde va la chapa.
// Con eso cada pixel del agua sabe si esta dentro o fuera del casco.

layout(push_constant) uniform PushConstants {
    mat4 view_projection;  // GpuSkinnedShadowPush (el vertice es skinned_shadow.vert)
    uint bone_offset;
    float height;
    float max_factor;
    uint mirrored;      // 1 = la malla esta reflejada (escala negativa)
    vec4 range;         // x = metros por encima del nivel, y = metros en total, z = lo que levantan las olas a lo que flota, w = 1: barca
} push;

layout(location = 0) out vec4 out_value;

void main() {
    float height = push.range.x - gl_FragCoord.z * push.range.y;
    float above = height - push.range.z;
    bool up = gl_FrontFacing != (push.mirrored != 0u);
    if (above > 0.0) out_value = vec4(up ? 1.0 : -1.0, 0.0, 0.0, -1000.0);
    else out_value = vec4(0.0, up ? 0.0 : 1.0, 0.0, above);
    if (push.range.w > 0.5) {
        if (above <= 0.0) out_value.b = up ? above : -above;
        out_value.a = 8.0 - clamp(height, -40.0, 3.0);
    }
}
