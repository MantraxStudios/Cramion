// Geometria virtualizada: lo que comparten el recorte por computo
// (virtual_cull.comp) y el task shader del G-buffer: la vista, los actores, las
// listas y la prueba de oclusion. VIRTUAL_SCENE_SET: en que set van.

layout(std140, set = VIRTUAL_SCENE_SET, binding = 0) uniform VirtualView {
    mat4 view_projection;      // con el jitter de este frame
    mat4 hiz_view_projection;  // la de la piramide Hi-Z del frame anterior
    vec4 planes[6];            // campo de vision en el mundo, normalizados
    vec4 lod_camera;           // desde donde se mide el detalle; w = cerca
    vec4 camera;               // desde donde se ve (cono); w = 0: ortografica (xyz = hacia donde mira)
    float detail;              // pixeles por unidad a 1 de distancia / umbral en pixeles
    float perspective;
    uint flags;                // ver kView...
    uint debug_view;           // 0 = no; 1 clusteres, 2 niveles, 3 grupos
    uint late_region;          // donde empieza en `entries` la lista de lo tapado
    uint second_region;        // y la de la segunda fase
    uint draw_args_stride;     // lotes: los contadores de la segunda fase van detras
    uint pad;
} vview;
const uint kViewPreviousHiz = 1u;  // hay piramide del frame anterior: fase 0 con oclusion
const uint kViewTwoPhases = 2u;    // habra segunda fase con la piramide de este frame

struct VChunk {
    uint draw;
    uint first_node;
    uint count;
    uint pad;
};
layout(std430, set = VIRTUAL_SCENE_SET, binding = 1) readonly buffer VirtualDraws { VDraw draws[]; };
layout(std430, set = VIRTUAL_SCENE_SET, binding = 2) readonly buffer VirtualChunks { VChunk chunks[]; };
// Listas de nodos, de 3 palabras: actor, nodo y mascara de sus clusteres.
layout(std430, set = VIRTUAL_SCENE_SET, binding = 3) buffer VirtualEntries { uint entries[]; };
// Contadores de 4 palabras: por lote y fase VkDrawMeshTasksIndirectCommandEXT
// (la cuenta en x) y por modelo, detras, el despacho de lo tapado (x = grupos de
// 64, w = la cuenta).
layout(std430, set = VIRTUAL_SCENE_SET, binding = 4) buffer VirtualArgs { uvec4 args[]; };
layout(std430, set = VIRTUAL_SCENE_SET, binding = 5) buffer VirtualStats { uint vstats[]; };
const uint kStatNodes = 0u;             // nodos que pasan (las dos fases)
const uint kStatNodesOccluded = 1u;     // tapados del todo
const uint kStatClusters = 2u;          // clusteres dibujados
const uint kStatTriangles = 3u;
const uint kStatClustersOccluded = 4u;
const uint kStatLateClusters = 5u;      // de los dibujados, los de la segunda fase
layout(set = VIRTUAL_SCENE_SET, binding = 6) uniform sampler2D hiz;

struct VEntry {
    uint draw;
    uint node;
    uint mask;
};
VEntry readEntry(uint slot) { return VEntry(entries[slot * 3u], entries[slot * 3u + 1u], entries[slot * 3u + 2u]); }
void writeEntry(uint slot, VEntry entry) {
    entries[slot * 3u] = entry.draw;
    entries[slot * 3u + 1u] = entry.node;
    entries[slot * 3u + 2u] = entry.mask;
}

// Lo que hoy parece tapado se vuelve a mirar en la segunda fase.
void pushLate(VDraw draw, VEntry entry) {
    uint slot = atomicAdd(args[draw.late_args].w, 1u);
    // Un grupo de 64 mas cada 64: justo los que hacen falta.
    if ((slot & 63u) == 0u) atomicAdd(args[draw.late_args].x, 1u);
    writeEntry(vview.late_region + draw.late_first + slot, entry);
}

bool sphereInView(vec3 center, float radius) {
    for (int i = 0; i < 6; ++i) {
        if (dot(vview.planes[i].xyz, center) + vview.planes[i].w < -radius) return false;
    }
    return true;
}

// Una caja del modelo (ya girada: centro y tres medios ejes en el mundo).
bool boxInView(vec3 center, vec3 x, vec3 y, vec3 z) {
    for (int i = 0; i < 6; ++i) {
        vec3 n = vview.planes[i].xyz;
        float reach = abs(dot(n, x)) + abs(dot(n, y)) + abs(dot(n, z));
        if (dot(n, center) + vview.planes[i].w < -reach) return false;
    }
    return true;
}

// Tapada entera por lo que hay en la piramide Hi-Z (la misma prueba que
// cull.comp, con la caja girada en vez de la alineada con el mundo).
bool boxOccluded(mat4 m, vec3 center, vec3 x, vec3 y, vec3 z) {
    vec4 c = m * vec4(center, 1.0);
    vec4 cx = m * vec4(x, 0.0);
    vec4 cy = m * vec4(y, 0.0);
    vec4 cz = m * vec4(z, 0.0);
    // Una esquina detras de la camara (o casi): la caja la rodea, se ve.
    if (c.w - abs(cx.w) - abs(cy.w) - abs(cz.w) <= 0.001) return false;
    vec2 uv_min = vec2(1.0);
    vec2 uv_max = vec2(0.0);
    float nearest = 1.0;
    for (int i = 0; i < 8; ++i) {
        vec4 clip = c + ((i & 1) != 0 ? cx : -cx) + ((i & 2) != 0 ? cy : -cy) + ((i & 4) != 0 ? cz : -cz);
        vec3 ndc = clip.xyz / clip.w;
        vec2 uv = ndc.xy * 0.5 + 0.5;
        uv_min = min(uv_min, uv);
        uv_max = max(uv_max, uv);
        nearest = min(nearest, ndc.z);
    }
    if (nearest <= 0.0) return false;
    // Fuera de la imagen de la piramide (la del frame anterior mira a otro sitio):
    // de ahi no se sabe nada.
    if (any(greaterThan(uv_min, vec2(1.0))) || any(lessThan(uv_max, vec2(0.0)))) return false;
    uv_min = clamp(uv_min, vec2(0.0), vec2(1.0));
    uv_max = clamp(uv_max, vec2(0.0), vec2(1.0));
    // El nivel en el que el rectangulo mide como mucho un texel: lo cubren 2x2.
    vec2 extent = (uv_max - uv_min) * vec2(textureSize(hiz, 0));
    int level = clamp(int(ceil(log2(max(max(extent.x, extent.y), 1.0)))), 0, textureQueryLevels(hiz) - 1);
    ivec2 size = textureSize(hiz, level);
    ivec2 p0 = clamp(ivec2(uv_min * vec2(size)), ivec2(0), size - 1);
    ivec2 p1 = clamp(ivec2(uv_max * vec2(size)), ivec2(0), size - 1);
    float farthest = max(max(texelFetch(hiz, p0, level).r, texelFetch(hiz, ivec2(p1.x, p0.y), level).r),
                         max(texelFetch(hiz, ivec2(p0.x, p1.y), level).r, texelFetch(hiz, p1, level).r));
    return nearest > farthest;
}
