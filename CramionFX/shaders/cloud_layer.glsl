// Las nubes volumetricas ya trazadas, delante de cualquier cosa: el cielo, una
// montana, el mar, una particula. La lee todo lo que pinta la escena
// (lighting_body.glsl, water.frag, path_trace_common.glsl y, por
// transparent_fog_common.glsl, lo transparente).
//
// La imagen (cloud_resolve.comp, media resolucion) tiene dos capas:
//   0: rgb = luz que ponen, a = lo que dejan ver
//   1: x = donde empiezan y y = distancia media, por su opacidad (km);
//      z = hasta donde llego el rayo (km; muy grande = cielo), w = cuadros sumados
//
// El rayo se corta en lo que se ve, asi que casi siempre vale tal cual. Si algo
// esta mas cerca que eso (una particula, el borde de una montana) se rehace
// cuanta nube queda delante con la densidad media del tramo.

const float kCloudInfinite = 6.0e4;  // km: mas alla no hay limite

// Lo que hay de una nube (light, transmittance) hasta `distance_km`. `reach_km` es
// hasta donde llego su rayo: ahi sale la nube entera, sin salto.
vec4 cloudUntil(vec4 cloud, vec2 weighted, float distance_km, float reach_km) {
    float opacity = 1.0 - cloud.a;
    if (opacity < 0.002) return cloud;
    float front = weighted.x / opacity;
    float mean = max(weighted.y / opacity, front + 1.0e-4);
    if (distance_km <= front) return vec4(0.0, 0.0, 0.0, 1.0);
    // Extincion media: la que deja la distancia media donde esta.
    float tau = -log(max(cloud.a, 1.0e-4));
    float extinction = max(1.0 - tau * cloud.a / opacity, 0.02) / (mean - front);
    // (Un velo cercano y, detras, otra nube: con la densidad media, al final del
    // rayo aun faltaba nube, y la mitad de los puntos de una ladera, un pelo mas
    // cerca que su rayo, salian como una trama.)
    float left = max(exp(-extinction * (reach_km - front)), cloud.a);
    float seen = min((1.0 - exp(-extinction * (distance_km - front))) / max(1.0 - left, 1.0e-4), 1.0);
    return vec4(cloud.rgb * seen, 1.0 - opacity * seen);
}

// rgb = luz que ponen las nubes delante de un punto a `distance_to_point` m,
// a = lo que dejan ver de el. Se mezcla: color * a + rgb. `mean` = a cuantos
// metros estan (de media; 0 si no hay).
vec4 cloudLayer(sampler2DArray map, vec2 uv, float distance_to_point, out float mean) {
    float distance_km = distance_to_point * 0.001;
    vec4 cloud = textureLod(map, vec3(uv, 0.0), 0.0);
    vec4 info = textureLod(map, vec3(uv, 1.0), 0.0);
    // Un vecino cortado antes de llegar a este punto (la montana de al lado) no
    // sabe que hay detras: sin quitarlo sale un hilo en los bordes.
    vec4 limits = textureGather(map, vec3(uv, 1.0), 2);
    vec4 reaches = step(vec4(min(distance_km, kCloudInfinite) * 0.96), limits);
    if (reaches != vec4(1.0) && reaches != vec4(0.0)) {
        ivec2 size = textureSize(map, 0).xy;
        vec2 p = uv * vec2(size) - 0.5;
        ivec2 base = ivec2(floor(p));
        vec2 f = p - vec2(base);
        // Orden de textureGather: (0,1), (1,1), (1,0), (0,0).
        vec4 w = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
        w *= mix(vec4(1.0e-3), vec4(1.0), reaches);
        w /= max(dot(w, vec4(1.0)), 1.0e-5);
        ivec2 last = size - 1;
        const ivec2 kCorner[4] = ivec2[4](ivec2(0, 1), ivec2(1, 1), ivec2(1, 0), ivec2(0, 0));
        cloud = vec4(0.0);
        info = vec4(0.0);
        for (int i = 0; i < 4; ++i) {
            ivec2 q = clamp(base + kCorner[i], ivec2(0), last);
            cloud += texelFetch(map, ivec3(q, 0), 0) * w[i];
            info += texelFetch(map, ivec3(q, 1), 0) * w[i];
        }
    }
    mean = min(1000.0 * info.y / max(1.0 - cloud.a, 1.0e-3), distance_to_point);
    if (distance_km >= kCloudInfinite || distance_km >= info.z) return cloud;
    return cloudUntil(cloud, info.xy, distance_km, info.z);
}

vec4 cloudLayer(sampler2DArray map, vec2 uv, float distance_to_point) {
    float mean;
    return cloudLayer(map, uv, distance_to_point, mean);
}

// Cuanta luz del sol llega a un punto a traves de la capa (cloud_shadow.comp).
// `area` = lights.cloud_shadow: xy = centro de los mapas (x, z), z = lado del
// cercano (0 = sin sombras), w = lado del lejano. El punto se lleva a y = 0 por
// el rayo del sol (el mapa guarda ese mismo rayo) y se mira a que altura entra
// la luz en la nube: lo que asoma por encima esta al sol.
float cloudSunlight(sampler2DArray map, vec4 area, vec3 world_position, vec3 to_sun) {
    if (area.z <= 0.0 || to_sun.y <= 0.02) return 1.0;
    vec2 ground = world_position.xz - to_sun.xz * (world_position.y / to_sun.y) - area.xy;
    float reach = max(abs(ground.x), abs(ground.y));
    if (reach >= area.w * 0.5) return 1.0;
    float far_part = smoothstep(0.40, 0.48, reach / area.z);
    vec2 light = vec2(1.0);
    if (far_part < 1.0) {
        vec4 s = textureLod(map, vec3(ground / area.z + 0.5, 0.0), 0.0);
        light.x = max(s.r, exp(-s.b * max(s.g - world_position.y, 0.0)));
    }
    if (far_part > 0.0) {
        vec4 s = textureLod(map, vec3(ground / area.w + 0.5, 1.0), 0.0);
        light.y = max(s.r, exp(-s.b * max(s.g - world_position.y, 0.0)));
    }
    return mix(mix(light.x, light.y, far_part), 1.0, smoothstep(0.42, 0.5, reach / area.w));
}

// --- El cielo nublado en todas direcciones (cloud_dome.comp) ---
// Para lo que refleja un cielo que no esta en pantalla (el mar, los espejos con
// rayos). Es un disco en las capas 2 (nitida) y 3 (borrosa) del mapa de sombras:
// el cenit en el centro y el horizonte en el borde, con mas texeles cerca del
// horizonte (0,1 grados por texel en el, 0,3 a 25 grados, 1 en el cenit).
const float kCloudDomeRim = 0.49609375;  // radio del horizonte: 254 de 512 texeles

// Donde esta una direccion unitaria (por debajo del horizonte, el horizonte).
vec2 cloudDomeUv(vec3 direction) {
    float y = clamp(direction.y, 0.0, 1.0);
    float q = 1.0 - sqrt((1.0 - y) / (1.0 + y));
    float across = length(direction.xz);
    vec2 azimuth = across > 1.0e-5 ? direction.xz / across : vec2(1.0, 0.0);
    return 0.5 + azimuth * (kCloudDomeRim * (1.0 - 2.5 * q / (1.0 + 1.5 * q)));
}

vec3 cloudDomeDirection(vec2 uv) {
    vec2 p = (uv - 0.5) / kCloudDomeRim;
    float r = length(p);
    float f = 1.0 - min(r, 1.0);
    float t = 1.0 - f / (2.5 - 1.5 * f);
    vec2 azimuth = r > 1.0e-5 ? p / r : vec2(1.0, 0.0);
    return vec3(azimuth.x * 2.0 * t, 1.0 - t * t, azimuth.y * 2.0 * t) / (1.0 + t * t);
}

// Las nubes que se ven desde `position` hacia `direction` (unitaria): rgb = la luz
// que ponen, a = lo que dejan ver del cielo. Se mezcla: cielo * a + rgb. Por debajo
// del horizonte da lo del horizonte. `blur`: 0 nitido .. 1 la media de unos 10
// grados. `map` = el mapa de sombras de las nubes. Sin nubes (o con la foto HDR del
// cielo) y en el modo compatible devuelve 0, 0, 0, 1.
vec4 cloudDome(sampler2DArray map, vec3 position, vec3 direction, float blur) {
    const vec4 kClear = vec4(0.0, 0.0, 0.0, 1.0);
#ifdef CRAMION_COMPAT
    return kClear;
#else
    // En una esquina que el disco no ocupa: x = base, y = cima (alturas de la
    // escena), z = 1 si hay nubes; y desde donde se miro.
    vec4 height = texelFetch(map, ivec3(1, 0, 2), 0);
    if (height.z < 0.5) return kClear;
    // Quien esta por encima de ellas no las tiene en su cielo.
    float below = 1.0 - smoothstep(height.x, mix(height.x, height.y, 0.7), position.y);
    if (below <= 0.0) return kClear;
    vec3 from = texelFetch(map, ivec3(0, 0, 2), 0).xyz;
    // El mismo trozo de la capa, aunque se mire desde otro sitio (con la curva
    // de la Tierra: hacia el horizonte no se va al infinito).
    float up = max(direction.y, 0.0);
    float rise = max(mix(height.x, height.y, 0.15) - position.y, 1.0);
    float reach = 2.0 * rise / (up + sqrt(up * up + 2.0 * rise / 6.36e6));
    vec3 seen = position + vec3(direction.x, up, direction.z) * reach - from;
    vec2 uv = cloudDomeUv(normalize(seen + vec3(0.01, 0.0, 0.0)));
    vec4 cloud = textureLod(map, vec3(uv, 2.0), 0.0);
    if (blur > 0.0) cloud = mix(cloud, textureLod(map, vec3(uv, 3.0), 0.0), min(blur, 1.0));
    return mix(kClear, cloud, below);
#endif
}

vec4 cloudDome(sampler2DArray map, vec3 position, vec3 direction) {
    return cloudDome(map, position, direction, 0.0);
}

// La media de todo el cielo, pesada por el coseno con el cenit (lo que le llega a
// un suelo llano), cuando basta un color: cielo * a + rgb. Cambia despacio. Sin
// nubes, con la foto HDR y en el modo compatible, 0, 0, 0, 1. (Los armonicos de la
// luz ambiente, irradiance_sh, ya llevan las nubes: esto es para quien lee el cubo
// del entorno. Las dos cosas a la vez las contarian dos veces.)
vec4 cloudDomeMean(sampler2DArray map) {
#ifdef CRAMION_COMPAT
    return vec4(0.0, 0.0, 0.0, 1.0);
#else
    return texelFetch(map, ivec3(2, 0, 2), 0);
#endif
}
