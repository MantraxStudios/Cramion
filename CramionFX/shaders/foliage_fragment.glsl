// Arboles en el G-buffer: corteza y hojas con sus texturas (arboles
// procedurales, TreeGenerator). Texturas:
//   tree_albedo: rgb color (sRGB), a recorte de las hojas
//   tree_normal: rg normal (xy, la z se reconstruye), b oclusion,
//                a rugosidad (corteza) / translucidez (hojas)
// Las hojas se recortan por el alfa, son de dos caras (el enves, mas palido
// y mate) y usan el modelo de Disney "subsurface" con su mapa de
// translucidez: a contraluz la copa se ilumina, menos en el interior (la
// oclusion de la copa, calculada en TreeGenerator, va en el alfa del color).
// La corteza lleva su normal map (base tangente de las derivadas), su
// rugosidad, musgo arriba y en el pie, o el pie oscuro y agrietado del abedul.
//
// Para que la copa se lea como un volumen y no como tarjetas de papel:
//   - La normal de la hoja es la de la copa mezclada con la de la tarjeta
//     (TreeGenerator); la cara que se ve sale del sentido del triangulo
//     (gl_FrontFacing), no de esa normal doblada, y en el enves solo se da la
//     vuelta la parte de la tarjeta (la de la copa se conserva).
//   - Cada hoja de la textura lleva su propia inclinacion en el normal map.
//   - Auto-sombra del sol dentro de la copa (surface_sun_shadow), mas fuerte
//     lejos, donde ya no llega el mapa de sombras.
//   - Variacion de color por zonas de la copa y borde de la hoja con un alfa
//     con ruido (el TAA lo funde: sin escalones en el recorte).
//
// Con FOLIAGE_BAKE (foliage_impostor_bake.frag) se hornea el impostor de un arbol: el mismo
// material visto de lejos, sin lo que cambia de un arbol a otro o de un frame a otro (su
// tono, las manchas del mundo, el grano, el sol), que lo pone foliage_impostor.frag.

#ifdef FOLIAGE_BAKE
// Un arbol quieto y solo (FoliageImpostors): sin set de la geometria.
layout(set = 0, binding = 2) uniform sampler2DArray tree_albedo;
layout(set = 0, binding = 3) uniform sampler2DArray tree_normal;
struct BakeState {
    vec4 offset;
};
const BakeState push = BakeState(vec4(0.0, 0.0, 0.0, 1.0));
#else
layout(set = 0, binding = 0) uniform CameraBuffer {
    mat4 view;
    mat4 projection;
    mat4 view_projection;
    mat4 inverse_view_projection;
    vec4 position;
    mat4 unjittered_view_projection;
    mat4 previous_view_projection;
    vec4 jitter;
    uvec4 motion;
} camera;

layout(set = 1, binding = 2) uniform sampler2DArray tree_albedo;
layout(set = 1, binding = 3) uniform sampler2DArray tree_normal;

// Igual que en foliage.vert (DrawPush de FoliagePass, 128 bytes).
layout(push_constant) uniform FoliagePush {
    mat4 light_view_projection;
    vec4 params;  // x segundos, y sombra (0/1), z viento, w segundos del frame anterior
    vec4 offset;  // xyz origen flotante, w alfa con ruido en las hojas (0/1)
    vec4 sun;     // xyz hacia el sol (mundo), w distancia de las sombras (0 = sin sombras)
    vec4 look;    // x arboles realistas (0/1)
} push;
#endif

layout(location = 0) in vec3 v_world_position;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec4 v_color;  // rgb tinte (1 = la textura), a oclusion
#ifndef FOLIAGE_BAKE
layout(location = 3) in vec4 v_current_clip;
layout(location = 4) in vec4 v_previous_clip;
#endif
layout(location = 5) in vec3 v_uv_layer;
layout(location = 6) in float v_leaf;
layout(location = 7) in float v_extra;  // corteza: musgo / pie oscuro del abedul; hoja: translucidez
layout(location = 8) in vec3 v_to_camera;
layout(location = 9) in float v_young;  // corteza joven (TreeGenerator): lisa; en el pino, anaranjada
layout(location = 10) in float v_crown_sun;  // hoja: luz del sol que entra en la copa (1 = toda)
layout(location = 11) flat in float v_fade;   // cambio de nivel de detalle (foliage_common.glsl)
layout(location = 12) flat in int v_surface;  // de que es; 0 = clasico (lo dice la capa)

#ifdef FOLIAGE_BAKE
layout(location = 0) out vec4 out_color;  // rgb lineal (sin el tono del arbol), a = hay arbol
layout(location = 1) out vec4 out_normal;  // xyz (ejes del arbol) * 0.5 + 0.5, a oclusion
layout(location = 2) out vec4 out_light;  // r translucidez, g hoja (0 = corteza)
#else
#include "gbuffer_surface.glsl"
#endif
#include "foliage_noise.glsl"

// Capas (TreeGenerator.h, kTreeLayer*).
const int kLayerBark = 0;
const int kLayerLeaves = 1;
const int kLayerNeedles = 2;
const int kLayerFrond = 3;
const int kLayerBirchBark = 4;
const int kLayerPineBark = 5;
const int kLayerBirchLeaves = 6;
const int kLayerWillowLeaves = 7;
const int kLayerFirNeedles = 8;
const int kLayerPineShoot = 10;

// Superficies del aspecto realista (TreeGenerator.h, kTreeSurface*): alli cada especie
// solo tiene dos capas, su corteza y sus hojas.
const int kSurfaceNeedles = 2;
const int kSurfaceFrond = 3;
const int kSurfaceBirchBark = 5;
const int kSurfacePineBark = 6;
const int kSurfaceDeadWood = 7;  // TreeAtlas.h: su otra capa es la corteza que le queda

// Que cara de la hoja es la "frontal" de Vulkan (gl_FrontFacing). Las
// tarjetas (TreeGenerator: emitCard y las frondas de la palmera) van en el
// orden {p0, p0 + 1, p1} = (+lado, +direccion): la normal geometrica del
// triangulo es -face (el enves). La proyeccion lleva la Y invertida
// (core::perspective, m[1][1] = -f) y el viewport es positivo, asi que la
// imagen no sale espejada: con frontFace CCW (el de por defecto) es frontal
// la cara hacia la que apunta la normal geometrica, el enves. Por eso la haz
// (face) NO es la frontal. Si alguna vez la copa se ve con el enves por
// fuera, se cambia esta constante.
const bool kLeafFrontIsFace = false;

// Mate: una hoja de verdad tiene poco brillo (cuticula fina) salvo con el
// sol rasante; con 0.4 la copa entera brillaba como plastico.
float leafRoughness(int layer) {
    if (layer == kLayerLeaves) return 0.55;        // roble
    if (layer == kLayerFrond) return 0.5;          // palmera: la mas brillante
    if (layer == kLayerBirchLeaves) return 0.58;
    if (layer == kLayerWillowLeaves) return 0.6;
    // Agujas: cilindros en todas direcciones, asi que el brillo se reparte (la
    // normal es casi la de la copa y con 0.6 el lado del sol salia blanco).
    if (layer == kLayerNeedles || layer == kLayerFirNeedles || layer == kLayerPineShoot) return 0.86;
    return 0.6;
}

#ifndef FOLIAGE_BAKE
// Pipeline PSX (psx_common.glsl): la textura sin filtrar con su mapeo afin, el
// recorte duro y la luz del vertice. Entre dos niveles de detalle se pinta uno.
void psxSurface() {
    bool leaf = v_leaf > 0.5;
    vec2 uv = psxUv(v_uv_layer.xy, v_previous_clip.xy * gl_FragCoord.w);
    vec4 texel = psxTexture(tree_albedo, vec3(uv, v_uv_layer.z), dFdx(v_uv_layer.xy), dFdy(v_uv_layer.xy));
    bool cut_out = (v_fade != 0.0 && (v_fade > 0.0 ? 0.5 < v_fade : 0.5 >= -v_fade)) || (leaf && texel.a < 0.4);
    vec3 albedo = pow(max(texel.rgb, vec3(0.0)), vec3(1.0 / 2.2)) * v_color.rgb;
    vec3 n = normalize(v_normal);
    surface_psx_light = v_current_clip;
    if (leaf) surface_sun_shadow = mix(1.0, clamp(v_crown_sun, 0.0, 1.0), 0.6);
    writeSurface(vec4(clamp(albedo, 0.0, 1.0), 1.0), n, n, vec3(0.0, 0.0, 1.0), n, 0.0, 1.0, mix(0.45, 1.0, v_color.a),
                 vec3(0.0), 0.0, v_world_position);
    writeVelocity(v_current_clip, v_previous_clip);
    if (cut_out) discard;
}
#endif

void main() {
#ifndef FOLIAGE_BAKE
    if (kPsx) {
        psxSurface();
        return;
    }
#endif
    bool leaf = v_leaf > 0.5;
    // Con TAA o DLSS cada pixel junta varios frames: aguanta un mip mas fino, y la copa se
    // ve hecha de hojas y no de manchas.
#ifdef FOLIAGE_BAKE
    float sharp = 0.0;  // (varias muestras por texel)
#else
    float sharp = leaf && v_surface != 0 && push.offset.w > 0.5 ? -0.8 : 0.0;
#endif
    vec4 texel = texture(tree_albedo, v_uv_layer, sharp);
    vec4 maps = texture(tree_normal, v_uv_layer, sharp);
    int layer = int(v_uv_layer.z + 0.5);
    // Recorte con un umbral con ruido (alfa "hashed"): el borde de la hoja
    // sale suave tras el TAA. En el nivel Bajo (offset.w = 0), 0.5 fijo de cerca
    // y, de lejos, un ruido pegado a la hoja (no tiembla sin TAA): alli el alfa
    // es casi uniforme y con 0.5 fijo la copa desaparecia entera.
#ifdef FOLIAGE_BAKE
    vec2 noise_pixel = gl_FragCoord.xy;
#else
    vec2 noise_pixel = gl_FragCoord.xy + camera.jitter.xy * 4096.0;
#endif
    // Cada tarjeta con su ruido: con el mismo para todas, en los arboles
    // lejanos (alfa casi uniforme) donde no pasaba una no pasaba ninguna de las
    // que tiene detras, y se veia a traves de la copa.
    float alpha_noise = fract(interleavedNoise(noise_pixel) + (leaf ? v_young * 43.7 : 0.0));
    float leaf_lod = textureQueryLod(tree_albedo, v_uv_layer.xy).y;
    vec2 leaf_cell = floor(v_uv_layer.xy * vec2(textureSize(tree_albedo, 0).xy) * exp2(-floor(leaf_lod)));
    float leaf_noise = hash21(leaf_cell + vec2(v_young * 91.7, v_uv_layer.z * 13.0));
    float alpha_cut = push.offset.w > 0.5 ? mix(0.35, 0.65, alpha_noise)
                                          : mix(0.5, mix(0.3, 0.6, leaf_noise), smoothstep(1.5, 3.5, leaf_lod));
    bool real = v_surface != 0;
    // El relieve de cada hoja se pierde en los mips (a quince metros mide un par de
    // texeles) y la ramita queda lisa: parece una sola hoja enorme. Aqui se le
    // devuelve: cada hoja se tuerce hacia su lado, y alguna falta. Las casillas
    // crecen con la distancia, dos pixeles como poco: no tiembla.
    vec3 grain = vec3(0.0);
#ifndef FOLIAGE_BAKE
    if (leaf && real) {
        const float kLeafTexels = 5.0;  // (log2) lo que mide una hoja en el dibujo
        float size = max(leaf_lod + 0.8, kLeafTexels);
        float step_down = floor(size);
        vec2 at = v_uv_layer.xy * vec2(textureSize(tree_albedo, 0).xy);
        uint card = uint(v_young * 255.0 + 0.5) + uint(v_uv_layer.z + 0.5) * 256u;
        grain = mix(cellNoise(floor(at * exp2(-step_down)), card), cellNoise(floor(at * exp2(-step_down - 1.0)), card + 7919u),
                    size - step_down) *
                smoothstep(0.8, 3.2, leaf_lod);
        alpha_cut += grain.z * 0.20;
    }
#endif
    bool cut_out = leaf && texel.a < alpha_cut;
    // Entre dos niveles de detalle, los dos se reparten los pixeles: el que se va
    // pierde los que gana el que llega (el TAA los funde y no se ve el salto).
    if (v_fade != 0.0) {
        float share = interleavedNoise(noise_pixel + vec2(31.0, 7.0));
        cut_out = cut_out || (v_fade > 0.0 ? share < v_fade : share >= -v_fade);
    }

    // Derivadas fuera de los if (flujo uniforme): la base tangente del normal
    // map (Schuler 2006, sin tangentes en los vertices) y la cara real.
    vec3 dp1 = dFdx(v_world_position);
    vec3 dp2 = dFdy(v_world_position);
    vec2 duv1 = dFdx(v_uv_layer.xy);
    vec2 duv2 = dFdy(v_uv_layer.xy);

    // La corteza es un tubo cerrado: su normal de vertice ya mira hacia fuera
    // (no se usa gl_FrontFacing: el orden de los triangulos del tubo no es el
    // "frontal" de Vulkan y la normal quedaba hacia dentro = tronco negro).
    // Las hojas son de dos caras. Su normal de vertice es 0.4 tarjeta + 0.6
    // copa: mirar si apunta a la camara decia "enves" en media copa aunque se
    // viera la haz (y al reves). La cara vista sale del orden de los
    // triangulos (kLeafFrontIsFace); en el enves solo se refleja la parte de
    // la tarjeta (2 x 0.4 de la cara, que alli es -g) y la de la copa sigue.
    vec3 n = normalize(v_normal);
    vec3 view = normalize(v_to_camera);
    vec3 g = cross(dp1, dp2);
    g = dot(g, g) > 1e-20 ? normalize(g) : n;
    if (dot(g, view) < 0.0) g = -g;  // la cara que se ve
    if (leaf && real && v_surface != kSurfaceFrond) {
        // Una ramita es un dibujo plano: de canto se ve una raya. Se deshace antes. De cerca,
        // la de hoja ancha bastante antes: a un tercio de su ancho sus hojas son pinceladas.
        float near_broad = v_surface == kSurfaceNeedles ? 0.0 : 1.0 - smoothstep(12.0, 32.0, length(v_to_camera));
        cut_out = cut_out || interleavedNoise(noise_pixel + vec2(5.0, 23.0)) >=
                                 smoothstep(0.05 + 0.10 * near_broad, 0.30 + 0.16 * near_broad, dot(g, view));
    }
#ifndef CRAMION_COMPAT
    // Lo recortado (tres de cada cuatro pixeles de una tarjeta) se deja aqui: solo sigue
    // para las derivadas de sus vecinos, y donde no los tiene se ahorra todo lo que queda.
    if (cut_out) demote;
#endif
    bool back_side = leaf && (gl_FrontFacing != kLeafFrontIsFace);
    if (back_side) n = normalize(n + 0.8 * g);
    // En la hoja la base tangente se hace sobre la cara vista (g): la normal
    // doblada hacia la copa puede quedar casi en el plano de la tarjeta y la
    // base salia degenerada. El relieve (lo que el mapa aparta de la cara) se
    // suma despues a la normal de la copa.
    vec3 frame_n = leaf ? g : n;
    vec3 dp2perp = cross(dp2, frame_n);
    vec3 dp1perp = cross(frame_n, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = inversesqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    // Hoja: nervios e inclinacion propia de cada hoja (TreeGenerator), enteros.
    vec2 txy = maps.rg * 2.0 - 1.0;
    vec3 tn = vec3(txy, sqrt(max(1.0 - dot(txy, txy), 0.0)));
    vec3 mapped = normalize(mat3(t * invmax, b * invmax, frame_n) * tn);
    vec3 normal = leaf ? normalize(n + (mapped - frame_n) + grain * 0.75) : mapped;
    vec3 tangent_normal = normalize(tn);

    // Color: textura (sRGB, ya lineal al leerla; writeSurface la quiere en
    // sRGB) por el tinte de la especie y del arbol.
    vec3 albedo = pow(max(texel.rgb, vec3(0.0)), vec3(1.0 / 2.2)) * v_color.rgb;
    float occlusion = v_color.a * mix(1.0, maps.b, leaf ? 0.8 : 1.0);
    float roughness;

    if (leaf) {
        roughness = real ? (v_surface == kSurfaceNeedles ? 0.86 : v_surface == kSurfaceFrond ? 0.55 : 0.66) : leafRoughness(layer);
        // Variacion por zonas de la copa (mas amarilla o mas azulada) y el
        // interior (oclusion de la copa) mas apagado y frio que el borde al sol.
        // (Las hojas escaneadas ya traen su color y cada individuo el suyo: menos.)
#ifndef FOLIAGE_BAKE
        float patch_noise = valueNoise(v_world_position.xz * 0.6 + v_world_position.y * 0.4);
        albedo *= real ? mix(vec3(0.95, 0.97, 1.01), vec3(1.05, 1.03, 0.96), patch_noise)
                       : mix(vec3(0.9, 0.95, 1.02), vec3(1.1, 1.06, 0.9), patch_noise);
#endif
        albedo *= mix(vec3(0.85, 0.92, 0.88), real ? vec3(1.03, 1.03, 0.97) : vec3(1.06, 1.06, 0.92), smoothstep(0.3, 0.9, v_color.a));
#ifndef FOLIAGE_BAKE
        if (real) {
            // Un verde algo apagado: el de una hoja al aire, con su polvo y su cera.
            albedo = mix(vec3(dot(albedo, vec3(0.2126, 0.7152, 0.0722))), albedo, 0.86);
            albedo *= 1.0 + grain.y * 0.20;
            occlusion *= 1.0 - 0.42 * abs(grain.x);
        }
#endif
        if (back_side) {
            // Enves: mas palido, algo mas amarillo y mate.
            float luma = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
            albedo = mix(albedo, vec3(luma) * vec3(1.08, 1.1, 0.78), real ? 0.22 : 0.3) * (real ? 1.06 : 1.12);
            roughness = min(roughness + 0.12, 1.0);
        }
#ifndef FOLIAGE_BAKE
        // Auto-sombra del sol en la copa: las hojas del lado de la sombra y
        // las de dentro. La da sobre todo el mapa de sombras (los arboles lo
        // proyectan, tambien los lejanos); mas alla de donde llega con detalle
        // (push.sun.w), o sin sombras, esto es lo unico.
        // Con ruido antes de los 8 niveles del G-buffer (el TAA lo funde).
        float sun_fade = push.sun.w > 0.0
                             ? 0.15 + 0.85 * smoothstep(0.5 * push.sun.w, push.sun.w, length(v_to_camera))
                             : 1.0;
        float crown_shadow = mix(1.0, clamp(v_crown_sun, 0.0, 1.0), 0.85 * sun_fade);
        float shadow_noise = interleavedNoise(noise_pixel + vec2(17.0, 59.0));
        surface_sun_shadow = clamp(crown_shadow + (shadow_noise - 0.5) / 7.0, 0.0, 1.0);
#endif
        // Translucidez: la del mapa (los nervios y lo seco, menos) por la de la
        // tarjeta, y menos dentro de la copa (alli llega menos luz; la sombra de
        // la cara de atras ya oscurece lo tapado). Con 0.6 y 0.25 dentro, las
        // copas a contraluz salian casi negras.
        // (Las escaneadas dejan pasar lo mismo que reflejan, como las de verdad: solo se nota
        // a contraluz.)
        float translucency = clamp(maps.a * v_extra * mix(0.45, 1.0, v_color.a) * (real ? 0.5 : 0.9), 0.0, 1.0);
#ifdef FOLIAGE_BAKE
        out_light = vec4(translucency, 1.0, 0.0, 0.0);
#else
        // Modelo de Disney 3: hoja fina (g subsurface, b translucidez, a grosor; el de las
        // realistas es kTreeLeafThickness de disney_brdf.glsl: sin espejo de canto).
        surface_shading = vec4(3.0 / 255.0, 0.25, translucency, real ? 15.0 / 255.0 : 0.1);
#endif
    } else {
#ifdef FOLIAGE_BAKE
        out_light = vec4(0.0);
#endif
        roughness = clamp(maps.a, 0.3, 1.0);
        // Zonas anchas mas claras y mas oscuras, mas calidas y mas grises: la
        // textura se repite varias veces en un tronco grande y se notaba. Con
        // la direccion de la normal (sigue alrededor sin costura) y la v.
        float around = v_normal.x * 1.9 + v_normal.z * 1.3;
        float wide = valueNoise(vec2(around, v_uv_layer.y * 0.47) + 11.3) * 0.65 +
                     valueNoise(vec2(around * 2.3 + 5.1, v_uv_layer.y * 1.37)) * 0.35;
        albedo *= mix(vec3(0.8, 0.78, 0.75), vec3(1.13, 1.14, 1.16), wide);
        if (real ? v_surface == kSurfaceBirchBark : layer == kLayerBirchBark) {
            // Pie del abedul: corteza oscura, gruesa y agrietada.
            float foot = clamp(v_extra, 0.0, 1.0);
            vec3 dark = vec3(0.16, 0.14, 0.12) * (0.55 + 0.7 * maps.b);
            albedo = mix(albedo, dark, foot * 0.85);
            roughness = mix(roughness, 0.95, foot);
            occlusion *= mix(1.0, 0.75 + 0.25 * maps.b, foot);
        } else if (v_surface == kSurfaceDeadWood) {
            // Arbol muerto: madera al aire, gris y a hebras, y placas de la corteza que
            // tuvo, que se despegan por abajo (v_extra: cuanta queda; mas en el pie).
            float at = v_uv_layer.y;
            float worn = valueNoise(vec2(around * 1.6 + 4.0, at * 0.8)) * 0.52 + valueNoise(vec2(around * 4.7, at * 3.3)) * 0.30 +
                         valueNoise(vec2(around * 17.0, at * 13.0)) * 0.18;
            float edge = v_extra - worn;
            float bark = smoothstep(0.0, 0.025, edge);
            vec4 old = textureLod(tree_albedo, v_uv_layer + vec3(0.0, 0.0, 1.0), leaf_lod);
            vec4 old_maps = textureLod(tree_normal, v_uv_layer + vec3(0.0, 0.0, 1.0), leaf_lod);
            vec2 old_xy = old_maps.rg * 2.0 - 1.0;
            vec3 old_normal = normalize(mat3(t * invmax, b * invmax, frame_n) * vec3(old_xy, sqrt(max(1.0 - dot(old_xy, old_xy), 0.0))));
            // Al sol y a la lluvia, la madera pierde el color: gris plata.
            albedo = mix(vec3(dot(albedo, vec3(0.2126, 0.7152, 0.0722))) * vec3(1.02, 1.0, 0.97), albedo, 0.45);
            // Bajo el borde de la placa, su sombra; el canto, mas claro.
            float under = smoothstep(-0.055, 0.0, edge) * (1.0 - bark);
            float lip = bark * (1.0 - smoothstep(0.025, 0.055, edge));
            albedo = mix(albedo * (1.0 - 0.5 * under), pow(max(old.rgb, vec3(0.0)), vec3(1.0 / 2.2)) * vec3(0.86, 0.79, 0.72) * (1.0 + 0.35 * lip), bark);
            normal = normalize(mix(normal, old_normal, bark));
            occlusion = v_color.a * mix(maps.b * (1.0 - 0.45 * under), old_maps.b, bark);
            roughness = mix(max(roughness, 0.8), 0.95, bark);
        } else {
            // Corteza joven: las ramas finas, lisas (sin las placas ni los
            // surcos del tronco viejo); en el pino, anaranjada y en laminas,
            // como la parte alta del tronco del pino silvestre.
            float young = clamp(v_young, 0.0, 1.0);
            if (young > 0.0) {
                if (real) {
                    // La foto es la de su pie, gruesa y parda: en lo alto del pino, laminas finas
                    // y anaranjadas que se levantan, con el gris de debajo a trozos.
                    if (v_surface == kSurfacePineBark) {
                        float light = dot(texel.rgb, vec3(0.3, 0.5, 0.2));
                        float flakes = valueNoise(vec2(around * 9.0, v_uv_layer.y * 21.0)) * 0.55 + valueNoise(vec2(around * 23.0 + 7.0, v_uv_layer.y * 39.0)) * 0.45;
                        vec3 orange = mix(vec3(0.60, 0.38, 0.25), vec3(0.70, 0.49, 0.34), flakes) * (0.66 + 0.95 * sqrt(light)) * v_color.rgb;
                        albedo = mix(albedo, orange, young * (0.72 + 0.28 * smoothstep(0.30, 0.55, flakes)));
                        roughness = mix(roughness, 0.82, young);
                    }
                } else if (layer == kLayerPineBark) {
                    float flake = maps.b * 0.6 + texel.r * 0.8;
                    vec3 orange = vec3(0.6, 0.37, 0.22) * (0.75 + 0.35 * flake) * v_color.rgb;
                    albedo = mix(albedo, orange, young * 0.85);
                    roughness = mix(roughness, 0.72, young);
                }
                normal = normalize(mix(normal, n, young * (real ? 0.52 : 0.65)));
                occlusion = mix(occlusion, v_color.a, young * 0.5);
            }
            // Musgo: arriba de las ramas y en el pie, primero en los huecos
            // humedos (oclusion baja). Verde oliva apagado (lima no: el musgo
            // de un tronco a la sombra es oscuro y poco saturado).
            float moss = smoothstep(0.4, 0.8, v_extra + (0.55 - maps.b) * 0.45) * (1.0 - young * 0.7);
            vec3 moss_color = vec3(0.15, 0.19, 0.075) * (0.7 + 0.5 * maps.b);
            if (real) {
                // Por la cara norte (-z; el sol del ambiente sale por el este y pasa por
                // el sur), a corros y con su grano; v_extra trae lo que hay de humedad.
                vec3 q = v_world_position + push.offset.xyz;
                float patches = valueNoise(vec2(around * 1.7, q.y * 1.1)) * 0.6 + valueNoise(vec2(around * 5.3 + 3.0, q.y * 3.7)) * 0.4;
                float north = smoothstep(-0.35, 0.85, -v_normal.z);
                moss = smoothstep(0.46, 0.80, v_extra * (0.42 + 0.75 * north) + (patches - 0.5) * 0.75 + (0.55 - maps.b) * 0.40) * (1.0 - young * 0.8);
                float grain = valueNoise(vec2(around * 61.0, q.y * 73.0));
                moss_color = mix(vec3(0.17, 0.21, 0.08), vec3(0.33, 0.36, 0.13), grain * 0.7 + patches * 0.3) * (0.65 + 0.45 * maps.b);
            }
            albedo = mix(albedo, moss_color, moss * 0.8);
            roughness = mix(roughness, 0.97, moss);
            // El musgo esponjoso borra el relieve fino.
            normal = normalize(mix(normal, n, moss * 0.5));
        }
    }

#ifdef FOLIAGE_BAKE
    out_color = vec4(pow(clamp(albedo, 0.0, 1.0), vec3(2.2)), 1.0);
    out_normal = vec4(normal * 0.5 + 0.5, clamp(occlusion, 0.0, 1.0));
#else
    // Reflectancia de la hoja: menos en los nervios y huecos (oclusion del
    // mapa) y dentro de la copa (alli no llega el cielo que se reflejaria).
    bool needles = real ? v_surface == kSurfaceNeedles
                        : layer == kLayerNeedles || layer == kLayerFirNeedles || layer == kLayerPineShoot;
    float reflectance = leaf ? (needles ? 0.022 : 0.035) * mix(0.4, 1.0, maps.b) * mix(0.3, 1.0, v_color.a) : 0.03;
    if (leaf) {
        // De lejos una hoja mide menos de un pixel y cada texel junta muchas que
        // miran a todos lados: el brillo de espejo se reparte. Con la rugosidad de
        // una hoja suelta, el sol bajo por detras (reflejo de canto, Fresnel
        // casi 1) las dejaba blancas, como nevadas.
        float crowd = smoothstep(10.0, 55.0, length(v_to_camera));
        roughness = mix(roughness, 0.93, crowd);
        reflectance *= mix(1.0, 0.45, crowd);
    }
    writeSurface(vec4(clamp(albedo, 0.0, 1.0), 1.0), n, normal, tangent_normal, n, 0.0, roughness, occlusion, vec3(0.0),
                 reflectance, v_world_position);
    writeVelocity(v_current_clip, v_previous_clip);
#endif
#ifdef CRAMION_COMPAT
    if (cut_out) discard;
#endif
}
