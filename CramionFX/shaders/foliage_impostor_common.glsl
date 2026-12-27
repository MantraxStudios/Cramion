// Impostores de los arboles lejanos (FoliageImpostors): lo comun a su horneado y a su
// dibujo. Cada arbol se mira desde kImpostorYaws rumbos y kImpostorRows alturas y se
// guarda en un atlas, un rumbo por columna: cada altura de cada arbol es una franja, y en
// cada capa van cinco seguidas (480 pixeles: casi una potencia de dos en bloques de cuatro.
// Con otras medidas, la tarjeta reservaba casi el doble de lo que ocupan).

const int kImpostorYaws = 12;
const int kImpostorRows = 3;
const int kImpostorLayerRows = 5;
const vec2 kImpostorTile = vec2(64.0, 96.0);  // texeles de cada vista
const int kImpostorMips = 4;
const float kImpostorYawStep = 6.2831853 / 12.0;
const float kImpostorRowStep = 0.61086524;  // 35 grados: vistas a 0, 35 y 70

// Un arbol a escala 1, sin girar: el cilindro que lo envuelve.
struct ImpostorTree {
    vec4 center;  // xyz su centro desde el pie, w radio
    vec4 size;    // x media altura, y su hueco del atlas
};

// Donde esta en el atlas una vista del arbol de un hueco: columna, fila y capa.
vec3 impostorCell(float slot, float column, float row) {
    float strip = slot * float(kImpostorRows) + row;
    float layer = floor((strip + 0.5) / float(kImpostorLayerRows));
    return vec3(mod(column, float(kImpostorYaws)), strip - layer * float(kImpostorLayerRows), layer);
}

// Lo que se ve de ese cilindro desde un rumbo y una altura (FoliageImpostors::view).
struct ImpostorView {
    vec3 toward;  // hacia quien mira
    vec3 right;
    vec3 up;
    vec2 extent;  // medio ancho y medio alto
    float reach;  // lo que sobresale hacia quien mira
};

ImpostorView impostorView(float azimuth, float elevation, float radius, float half_height) {
    float ca = cos(azimuth), sa = sin(azimuth);
    float ce = cos(elevation), se = sin(elevation);
    ImpostorView v;
    v.toward = vec3(ca * ce, se, sa * ce);
    v.right = vec3(sa, 0.0, -ca);
    v.up = vec3(-se * ca, ce, -se * sa);
    v.extent = vec2(radius, half_height * ce + radius * abs(se));
    v.reach = radius * ce + half_height * abs(se);
    return v;
}

// Normal octaedrica con el polo en +z (hacia quien mira), en 0..1.
vec2 impostorEncodeNormal(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 e = n.z >= 0.0 ? n.xy : (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return e * 0.5 + 0.5;
}
vec3 impostorDecodeNormal(vec2 packed_normal) {
    vec2 e = packed_normal * 2.0 - 1.0;
    vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}
