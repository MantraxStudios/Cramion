#ifndef CRAMION_PSX_COMMON
#define CRAMION_PSX_COMMON
// Pipeline PSX (RenderPipeline::Psx, VulkanRenderer::setRenderPipeline): el
// aspecto de una consola de 1994 sobre el mismo G-buffer del motor. Aqui va lo
// que comparten las pasadas de geometria, el vidrio y la iluminacion.
//
// Todo cuelga de kPsx (constante de especializacion 30). Con false, que es lo
// de siempre, el driver quita este codigo al crear la pipeline y las realistas
// quedan como estaban. Con true:
//   - los vertices caen en la rejilla de la imagen virtual (psxSnap): el GTE de
//     la consola trabajaba en punto fijo y solo daba coordenadas de pantalla
//     enteras; por eso temblaban. Si se pide, tambien en una rejilla delante de
//     la camara, y con la profundidad a huecos: la consola no tenia Z-buffer;
//   - la luz se calcula POR VERTICE (psxVertexLight) y se interpola (Gouraud).
//     Viaja en los dos varyings de la velocidad: este pipeline no tiene TAA ni
//     desenfoque de movimiento, nadie la lee, y asi ninguna interfaz cambia
//     (tampoco las de los mesh shaders y la teselacion, que aqui no se usan);
//   - las UV se interpolan sin perspectiva (psxUv, mapeo afin);
//   - las texturas se leen sin filtrar, con un tope de tamano y con pocos
//     niveles de color (psxTexture, psxColor).
//
// Quien lo incluye fuera del set 0 de la geometria define antes PSX_BINDING.
#ifndef PSX_BINDING
#define PSX_BINDING 10
#endif

layout(constant_id = 30) const bool kPsx = false;

const int kMaxPsxLights = 32;  // GpuPsx::kMaxLights (GpuTypes.h)

struct PsxLight {
    vec4 position;   // xyz = mundo, w = alcance (m)
    vec4 color;      // rgb = color x intensidad (lineal), w = 1: no ilumina los voxeles (PointLight::skip_voxels)
    vec4 direction;  // foco: xyz = hacia donde apunta, w = coseno del angulo interior
    vec4 cone;       // x = coseno del exterior (< -1.5 = puntual), y = exponente de la caida lineal (0 = la fisica)
};

// GpuPsx (GpuTypes.h).
layout(set = 0, binding = PSX_BINDING) uniform PsxBuffer {
    vec4 grid;       // xy = pasos de la rejilla por unidad de NDC (0 = sin ajuste), z = mapeo afin (0..1), w = tope de lo que se tuerce (repeticiones de la textura)
    vec4 texels;     // x = lado maximo de las texturas (0 = el suyo), y = niveles por canal (0 = todos), z = 1: mips de lejos, w = sesgo de esos mips
    vec4 sun;        // xyz = hacia el sol (o la luna), w = cuanto cuenta la sombra del sol (0 = sin sombras)
    vec4 fog;        // x = desde (m), y = hasta (m), z = cantidad (0..1), w = cuanto es del color del cielo (0..1)
    vec4 fog_color;  // rgb = color propio de la niebla (lineal), w = luz del ambiente
    vec4 depth;      // orden sin Z-buffer: x = metros de cada hueco (0 = Z-buffer), yz = profundidad de la proyeccion, w = 1: ortografica
    vec4 fixed_point;  // rejilla delante de la camara, en unidades de recorte: x, y, w; w = 1: hay
    vec4 forward;      // metros hacia delante de un punto del mundo: dot(xyz, p) + w
    uvec4 info;      // x = luces, y = luz: 0 por vertice, 1 por pixel, 2 caras planas
    PsxLight lights[kMaxPsxLights];
} psx;

// El hueco de la tabla de orden en el que cae algo a `d` metros: su borde de
// detras, que es el que no deja a nadie fuera al descartar lo tapado (Hi-Z). De
// cerca se estrechan con la distancia, un decimo de ella: con los de siempre un
// arma en la mano cabria entera en uno.
float psxSortDepth(float d) {
    float slot = psx.depth.x;
    float near_zone = 10.0 * slot;
    float at = d < near_zone ? near_zone * (1.0 + log(max(d, 1e-4) / near_zone)) : d;
    at = ceil(at / slot) * slot;
    return at < near_zone ? near_zone * exp(at / near_zone - 1.0) : at;
}

// La profundidad de la proyeccion (0..1) de un punto del mundo, sin huecos: la
// necesita la iluminacion para saber donde esta (sombras, niebla).
float psxTrueDepth(vec3 position) {
    float d = max(dot(psx.forward.xyz, position) + psx.forward.w, 1e-4);
    return clamp(psx.depth.w > 0.5 ? psx.depth.y * d + psx.depth.z : psx.depth.y + psx.depth.z / d, 0.0, 1.0);
}

// Un vertice con la precision de la consola. Pegado a la camara (o detras) no:
// la division lo mandaria lejisimos y ese vertice lo recorta la GPU.
vec4 psxSnap(vec4 clip) {
    if (clip.w < 0.05) return clip;
    // Punto fijo delante de la camara: la posicion, a pasos de unos milimetros.
    if (psx.fixed_point.w > 0.5) {
        clip.xy = floor(clip.xy / psx.fixed_point.xy + 0.5) * psx.fixed_point.xy;
        if (psx.depth.w < 0.5) {
            float w = max(floor(clip.w / psx.fixed_point.z + 0.5) * psx.fixed_point.z, 0.05);
            clip.z += psx.depth.y * (w - clip.w);  // (z = y * w + z: sigue a su w)
            clip.w = w;
        }
    }
    // Y en la pantalla, en pixeles enteros de la imagen.
    if (psx.grid.x > 0.0) clip.xy = floor(clip.xy / clip.w * psx.grid.xy + 0.5) / psx.grid.xy * clip.w;
    // Sin Z-buffer: los tres vertices de un triangulo pequeno caen en el mismo
    // hueco que lo que tiene al lado, y gana el que se dibuja antes, entero.
    if (psx.depth.x > 0.0 && clip.z > 0.0 && clip.z < clip.w) {
        float z = clip.z / clip.w;
        z = psx.depth.w > 0.5 ? psx.depth.y * psxSortDepth((z - psx.depth.z) / psx.depth.y) + psx.depth.z
                              : psx.depth.y + psx.depth.z / psxSortDepth(clip.w);
        clip.z = clamp(z, 0.0, 0.9999999) * clip.w;  // (1 es el cielo)
    }
    return clip;
}

// Lo que queda de una luz a `d` metros: la misma caida que la iluminacion
// realista (attenuation de lighting_body.glsl) y, en las de particula, la
// lineal de light_clusters.glsl.
float psxFalloff(PsxLight light, float d) {
    float ratio = d / max(light.position.w, 0.0001);
    if (light.cone.y > 0.0) return pow(clamp(1.0 - ratio, 0.0, 1.0), light.cone.y);
    float window = clamp(1.0 - ratio * ratio * ratio * ratio, 0.0, 1.0);
    return window * window / (d * d + 1.0);
}

// Luz de las luces locales (rgb) y coseno del sol (a) en un punto: `front` para
// la cara a la que apunta la normal y `back` para la otra (laminas de dos caras).
void psxLight(vec3 position, vec3 normal, bool voxel, out vec4 front, out vec4 back) {
    front = vec4(0.0);
    back = vec4(0.0);
    vec3 n = dot(normal, normal) > 1e-12 ? normalize(normal) : vec3(0.0, 1.0, 0.0);
    uint count = min(psx.info.x, uint(kMaxPsxLights));
    for (uint i = 0u; i < count; ++i) {
        PsxLight light = psx.lights[i];
        if (voxel && light.color.w > 0.5) continue;
        vec3 to_light = light.position.xyz - position;
        float d = length(to_light);
        if (d >= light.position.w) continue;
        to_light /= max(d, 0.0001);
        float amount = psxFalloff(light, d);
        if (light.cone.x > -1.5) {
            float cone = clamp((dot(-to_light, light.direction.xyz) - light.cone.x) /
                                   max(light.direction.w - light.cone.x, 0.0001), 0.0, 1.0);
            amount *= cone * cone;
        }
        float facing = dot(n, to_light);
        front.rgb += light.color.rgb * (amount * max(facing, 0.0));
        back.rgb += light.color.rgb * (amount * max(-facing, 0.0));
    }
    float sun = dot(n, psx.sun.xyz);
    front.a = max(sun, 0.0);
    back.a = max(-sun, 0.0);
}

// La de un vertice. Con la luz por pixel la calcula writeSurface.
void psxVertexLight(vec3 position, vec3 normal, bool voxel, out vec4 front, out vec4 back) {
    if (psx.info.y != 0u) {
        front = vec4(0.0);
        back = vec4(0.0);
        return;
    }
    psxLight(position, normal, voxel, front, back);
}

// Un color con los niveles por canal de la consola (31 = 15 bits), en sRGB.
vec3 psxColor(vec3 color) {
    if (psx.texels.y < 0.5) return color;
    return floor(clamp(color, 0.0, 1.0) * psx.texels.y + 0.5) / psx.texels.y;
}

#ifdef CRAMION_PSX_FRAGMENT
// La UV con el mapeo afin de la consola, que no dividia por la profundidad.
// `affine` es la interpolada en linea recta en la pantalla: la UV x w del
// vertice, por gl_FragCoord.w (1 / w) aqui. Lo que se aparta de la buena va
// acotado: alli los suelos se partian en trozos pequenos; con el de un motor de
// ahora (un cuadrado de cien metros) la textura se iria a cualquier sitio.
vec2 psxUv(vec2 uv, vec2 affine) {
    vec2 shift = affine - uv;
    return uv + shift * (psx.grid.z * psx.grid.w / (psx.grid.w + length(shift)));
}

// Centro del texel (xy) y mip (z) con los que leer sin filtrar una textura de
// `size` texeles. El mip es el primero que cabe en el tope de tamano; de lejos,
// si se piden, el que toca por lo que ocupa el pixel. Leyendo el centro del
// texel de un mip entero, el muestreador trilineal de siempre da ese texel.
vec3 psxTexel(vec2 uv, vec2 size, vec2 dx, vec2 dy) {
    float lod = psx.texels.x > 0.0 ? ceil(max(log2(max(size.x, size.y) / psx.texels.x), 0.0) - 0.001) : 0.0;
    if (psx.texels.z > 0.5) {
        vec2 across = dx * size;
        vec2 down = dy * size;
        float footprint = max(max(dot(across, across), dot(down, down)), 1e-8);
        lod = max(lod, floor(0.5 * log2(footprint) + psx.texels.w));
    }
    vec2 grid = max(floor(size * exp2(-lod)), vec2(1.0));
    return vec3((floor(uv * grid) + 0.5) / grid, lod);
}

vec4 psxTexture(sampler2D map, vec2 uv, vec2 dx, vec2 dy) {
    vec3 texel = psxTexel(uv, vec2(textureSize(map, 0)), dx, dy);
    return textureLod(map, texel.xy, texel.z);
}

vec4 psxTexture(sampler2DArray map, vec3 uv, vec2 dx, vec2 dy) {
    vec3 texel = psxTexel(uv.xy, vec2(textureSize(map, 0).xy), dx, dy);
    return textureLod(map, vec3(texel.xy, uv.z), texel.z);
}
#endif

#endif
