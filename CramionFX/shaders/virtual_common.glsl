// Geometria virtualizada: los datos de la jerarquia de clusteres de un modelo
// (asset/ClusterHierarchy.h) y la decision de detalle, comunes a todos sus
// shaders (virtual_cull.comp, virtual_gbuffer.*, virtual_shadow.*).
//
// La decision es de cada GRUPO de clusteres: basta con su version simplificada
// si el error que mete, visto desde la camara, cabe en el umbral. Un cluster se
// dibuja si basta con el grupo del que salio y no basta con el suyo. Todos los
// clusteres de un grupo (de un lado y del otro del cambio de nivel) tienen que
// decidir lo mismo o quedaria un hueco: por eso los datos del grupo van copiados
// bit a bit en cada uno y las cuentas son `precise` (sin fundir productos y
// sumas, que cada shader podria hacer de otra manera) y sin raices ni divisiones.

// asset::HierarchyCluster
struct VCluster {
    vec4 center_radius;  // caja y esfera, en el espacio del modelo
    vec4 extent_error;   // media caja; w = error del grupo del que salio (0: la malla original)
    vec4 lod_sphere;     // esfera de ese grupo
    uint vertex_offset;
    uint triangle_offset;  // en palabras de 4 bytes
    uint cone;             // eje y corte, snorm8 (corte 127: sin cono)
    uint counts;           // vertices, triangulos, nivel y parte de su error que es forma, 8 bits cada uno
};

// asset::HierarchyNode
struct VNode {
    vec4 center_min_error;     // caja; w = el menor error de sus clusteres
    vec4 extent_parent_error;  // w = error de la version simplificada del grupo
    vec4 lod_sphere;           // esfera del grupo
    uint first_cluster;
    uint cluster_count;
    uint material;
    uint counts;  // triangulos (0-15); parte de cada error que es forma: del menor (16-23) y del padre (24-31)
};

// Un actor (y uno de sus materiales) en la vista: VirtualDraw en VirtualGeometry.h.
struct VDraw {
    vec4 row0;  // modelo -> mundo, por filas
    vec4 row1;
    vec4 row2;
    uint instance;    // su matriz en el buffer de huesos
    uint batch;       // lote (modelo x material)
    uint list_first;  // primer hueco del lote en las listas
    uint flags;       // bit 0: descartar lo que mira hacia atras
    float scale;      // la mayor de los tres ejes
    uint late_first;  // primer hueco de su modelo en la lista de lo tapado
    uint late_args;   // y su contador
    uint pad;
};

const uint kDrawCone = 1u;

vec3 toWorld(VDraw draw, vec3 p) {
    precise vec3 world;
    world.x = draw.row0.x * p.x + draw.row0.y * p.y + draw.row0.z * p.z + draw.row0.w;
    world.y = draw.row1.x * p.x + draw.row1.y * p.y + draw.row1.z * p.z + draw.row1.w;
    world.z = draw.row2.x * p.x + draw.row2.y * p.y + draw.row2.z * p.z + draw.row2.w;
    return world;
}

vec3 toWorldDirection(VDraw draw, vec3 v) {
    return vec3(dot(draw.row0.xyz, v), dot(draw.row1.xyz, v), dot(draw.row2.xyz, v));
}

// Basta con la version simplificada: el error en pantalla es
//   error * escala * pixeles_por_unidad / max(distancia - radio, cerca) <= umbral
// y `detail` = pixeles_por_unidad / umbral. `lod_camera`: xyz = camara, w = cerca
// (con camara ortografica, w = 1 y `perspective` = 0: no depende de la distancia).
bool groupIsEnough(float error, vec4 sphere, VDraw draw, vec4 lod_camera, float detail, float perspective) {
    vec3 center = toWorld(draw, sphere.xyz);
    precise vec3 d = center - lod_camera.xyz;
    precise float distance2 = d.x * d.x + d.y * d.y + d.z * d.z;
    precise float size = error * draw.scale * detail;
    precise float reach = size + sphere.w * draw.scale;
    precise float reach2 = reach * reach;
    // (kNoParentError: no hay nada mas simple.)
    return error < 3.0e38 && (size <= lod_camera.w || (perspective != 0.0 && reach2 <= distance2));
}

// Lo que de esos errores es forma (HierarchyCluster::shape, HierarchyNode::parentShape):
// con eso deciden las sombras. Un solo producto, asi que los dos lados de un cambio de
// nivel (el cluster y el nodo) dan los mismos bits.
float clusterShape(VCluster cluster) {
    precise float shape = cluster.extent_error.w * (float((cluster.counts >> 24u) + 1u) * (1.0 / 256.0));
    return shape;
}
float nodeParentShape(VNode node) {
    precise float shape = node.extent_parent_error.w * (float((node.counts >> 24u) + 1u) * (1.0 / 256.0));
    return shape;
}
// Ningun cluster del nodo tiene menos.
float nodeMinShape(VNode node) {
    precise float shape = node.center_min_error.w * (float((node.counts >> 16u) & 0xFFu) * (1.0 / 256.0));
    return shape;
}

uint clusterVertices(uint counts) { return counts & 0xFFu; }
uint clusterTriangles(uint counts) { return (counts >> 8u) & 0xFFu; }
uint clusterLevel(uint counts) { return (counts >> 16u) & 0xFFu; }

// El k-esimo bit puesto de una mascara (los clusteres que pasaron el task shader).
uint nthBit(uint mask, uint k) {
    for (uint i = 0u; i < k; ++i) mask &= mask - 1u;
    return uint(findLSB(mask));
}
