// Forma de las nubes volumetricas (VolumetricClouds): el campo del que salen
// la traza, la sombra en el suelo y la luz. Todo sale de una textura 3D de
// ruido que se repite (cloud_noise.comp).
//
// El campo es > 0 dentro de la nube y crece hacia dentro. Primero, a gran
// escala, las masas (en 3D: una nube engorda, se estrecha y sale por un lado;
// con un mapa en planta los costados eran paredes) menos una cupula que crece
// con la altura: se estrechan hacia arriba y tienen la base plana. A eso se le
// restan celdas redondeadas de tamano cada vez menor (bultos sobre bultos, la
// coliflor de un cumulo). La amplitud de cada tamano es la mitad de su celda
// medida en metros: mas, y los bultos se sueltan en bolas; menos, y la nube
// queda lisa.
//
// Antes de incluirlo:
//   uniform sampler3D cloud_noise;
//   CLOUD_COVERAGE, CLOUD_TYPE (0..1), CLOUD_BOTTOM, CLOUD_TOP (m),
//   CLOUD_ORIGIN (vec2: origen del mundo + viento, m, mod 168 km),
//   CLOUD_SLANT (vec2: cuanto se inclina la cima con el viento, m).

// Todas las escalas dividen 168 km: el origen flotante y el viento dan la
// vuelta a esa distancia sin que se note.
const float kCloudCells = 16800.0;   // masas: celdas de 4200, 2100 y 1050 m
const float kCloudRegions = 56000.0; // zonas con mas y con menos nube
const float kCloudPuffs = 5600.0;    // bultos de 1400, 700 y 350 m
const float kCloudFine = 700.0;      // de 175, 87 y 44 m
const float kCloudTiny = 87.5;       // de 22, 11 y 5.5 m

const vec3 kPuffAmount = vec3(0.205, 0.105, 0.054);
const vec3 kMidPuffs = vec3(0.110, 0.115, 0.095);
const vec3 kLoosePuffs = vec3(0.095, 0.120, 0.092);
const vec3 kFineAmount = vec3(0.0290, 0.0150, 0.0078);
const vec3 kMidFine = vec3(0.0500, 0.0290, 0.0160);
const vec3 kLooseFine = vec3(0.0600, 0.0400, 0.0260);
const vec3 kLooseTiny = vec3(0.0100, 0.0060, 0.0036);
const vec3 kTinyAmount = vec3(0.0042, 0.0023, 0.0013);
// Pendiente del campo en planta (1/m): lo pasa a metros hasta la superficie.
const float kCloudSlope = 0.00036;

struct CloudPoint {
    float inside;    // el campo: > 0 dentro de la nube
    float envelope;  // el campo sin restar bultos (cota por arriba: donde es < 0 no hay nube seguro)
    float slope;     // su pendiente (1/m)
    float lift;      // m: lo que queda aqui la base por encima de la de la capa
    float crease;    // 0 en lo alto de un bulto .. 1 en el hueco entre dos
    float body;      // 0 un resto suelto (se deshace en jirones) .. 1 el cuerpo de la nube
};

// 1 con poca nube (cumulos sueltos de buen tiempo) .. 0 de 0,40 de cobertura
// para arriba.
float cloudLoose() { return 1.0 - smoothstep(0.34, 0.48, CLOUD_COVERAGE); }

// 1 con el cielo abierto a trozos (hasta 0,55 de cobertura) .. 0 de 0,60 para
// arriba. Ahi una celda del ruido asoma sola delante de la nube: sin torcerla y
// sin mas relieve, es una bola lisa.
float cloudBroken() { return 1.0 - smoothstep(0.83, 0.895, CLOUD_COVERAGE); }

// Cuanto tiene que valer el campo para que haya nube.
float cloudNeed(float loose) {
    float c = CLOUD_COVERAGE;
    float few = 0.848 - 0.16 * c - 0.55 * c * c + 0.12 * (1.0 - smoothstep(0.0, 0.05, c));
    return mix(mix(1.12, 0.50, c), few, loose);
}

// Cuanto campo hace falta para que haya nube a la altura h (0 base .. 1 cima).
float cloudDome(float h, float type, float loose, out float slope) {
    float reach = mix(0.28, 1.0, smoothstep(0.05, 0.6, type));
    float need = mix(0.42, 0.27, type);
    float x = max(h, 0.0) / reach;
    // Cerca de la cima de la capa se cierra del todo: sin esto las torres mas
    // altas quedaban cortadas a cuchillo (y su sombra, con un borde recto).
    float over = max(x - 0.72, 0.0);
    slope = (need * 1.5 * sqrt(x) + 24.0 * over) / reach;
    float dome = need * x * sqrt(x) + 12.0 * over * over;
    // Las sueltas, mas anchas que altas.
    float grow = mix(1.7, 0.25, smoothstep(0.1, 1.0, type));
    slope = mix(slope, grow, loose);
    return mix(dome, grow * max(h, 0.0) + 12.0 * over * over, loose);
}

vec4 cloudRegions(vec3 p) { return textureLod(cloud_noise, vec3(p.xz / kCloudRegions, 0.71), 0.0); }

// El campo en un punto. `p` ya en el espacio de las nubes (cloudSpace), h su
// altura en la capa. detail: 1 bultos, 2 + finos, 3 + diminutos.
// regions: cloudRegions de un punto a menos de unos 300 m, que ahi casi no cambian.
CloudPoint cloudFieldIn(vec4 regions, vec3 p, float h, int detail) {
    CloudPoint point;
    float loose = cloudLoose();
    float broken = cloudBroken();
    float mid = broken - loose;  // ni sueltas ni cielo cerrado
    // (Las sueltas, estiradas cada zona a su manera: sin esto salian redondas.)
    vec2 across = p.xz + loose * (vec2(regions.a, regions.b) - 0.71) * vec2(1300.0, 1900.0);
    vec4 cells = textureLod(cloud_noise, vec3(across, p.y * mix(0.8, 0.35, loose)) / kCloudCells + vec3(0.0, 0.0, 0.37), 0.0);
    float field = dot(cells.gba, mix(vec3(0.50, 0.32, 0.18), vec3(0.36, 0.34, 0.30), loose)) + (regions.r - 0.5) * 0.55;
    float mass = field - cloudNeed(loose);
    // Las sueltas van por familias: alguna grande y, alrededor, muchas pequenas.
    mass += loose * ((regions.a - 0.72) * 0.34 + (cells.r - 0.67) * 0.50);
    // Una masa que apenas asoma ya es una nube con cuerpo, no una lamina.
    mass += 0.022 * tanh(mass / 0.05);
    // 0 estratos .. 1 cumulonimbos, con su variacion por zonas.
    float type = clamp(CLOUD_TYPE + (regions.g - 0.6) * 0.5, 0.0, 1.0);
    // Cada nube tiene su base a una altura algo distinta.
    point.lift = (70.0 * (1.0 - regions.b) + 65.0 * (1.0 - regions.a)) * mix(1.0, 0.4, loose);
    point.crease = 0.5;
    point.body = 1.0;

    float rise;
    point.envelope = mass + 0.185 - cloudDome(h, type, loose, rise);
    float up = rise / (CLOUD_TOP - CLOUD_BOTTOM);
    point.slope = sqrt(kCloudSlope * kCloudSlope + up * up);
    // Fuera se devuelve el campo con lo que quitarian los bultos de media: el
    // rayo hacia la luz lo lee sin saltos a un lado y otro del borde.
    point.inside = point.envelope - 0.45 * dot(kPuffAmount, vec3(1.0));
    if (point.envelope <= 0.0) return point;

    // Sin torcerlas, las celdas del ruido se ven: una nube pequena es una sola, y
    // sale redonda.
    p += broken * vec3(cells.a - 0.71, 0.0, cells.b - 0.71) * vec3(380.0, 0.0, 520.0);
    // A media cobertura, los bultos ademas se tuercen a lo ancho de cada uno (ondas
    // de 700 m, que caben justas en los 168 km). Lo fino no: salia peinado.
    vec3 bend = vec3(0.0);
    if (mid > 0.0) bend = mid * 70.0 * sin(p.zxy * 0.00897598 + 14.0 * cells.gba);
    vec4 puffs = textureLod(cloud_noise, (p + bend) * vec3(1.0, 1.0 + 0.35 * loose, 1.0) / kCloudPuffs, 0.0);
    // Los estratos, mas lisos.
    float rough = mix(0.45, 1.0, smoothstep(0.10, 0.45, type));
    float amount = rough * mix(0.75, 1.0, smoothstep(0.0, 0.3, h));
    vec3 whole = mix(kPuffAmount, kMidPuffs, mid);
    vec3 sizes = mix(whole, kLoosePuffs, loose);
    vec3 fine_sizes = mix(mix(kFineAmount, kMidFine, mid), kLooseFine, loose);
    vec3 tiny_sizes = mix(kTinyAmount, kLooseTiny, loose);
    // Lo que se deshace: lejos del centro de las grandes, y a trozos.
    float frail = loose * clamp(1.25 - 1.6 * smoothstep(0.78, 0.98, cells.g * 0.5 + cells.b * 0.5) + (cells.r - 0.67) * 5.0, 0.25, 1.0);
    // Bultos redondos en lo entero; en lo que se deshace, al reves: las hebras que quedan entre ellos.
    vec3 lumps = vec3(1.0) - puffs.gba;
    lumps = mix(lumps, puffs.gba - vec3(0.43), frail * vec3(0.0, 0.10, 0.35));
    float removed = dot(lumps, sizes) * amount + (loose * 0.60 + mid * 0.85) * (mix(0.67, 0.74, loose) - puffs.r);
    // La panza, con bultos grandes y suaves que cuelgan.
    point.lift += mix(75.0, 45.0, loose) * (1.0 - dot(puffs.gba, vec3(0.30, 0.45, 0.25)));
    float ragged = mix(2.0, 1.0, smoothstep(0.02, 0.22, h)) * rough;
    float s = point.envelope - removed;
    // Un bulto pequeno solo aguanta pegado al cuerpo que dejan los grandes. Los
    // que quedan sueltos (poco cuerpo y la masa grande apenas llega) no son
    // bolas: se deshacen en jirones, y los mas pequenos desaparecen.
    float body = point.envelope - ((1.0 - puffs.g) * whole.x + 0.45 * (whole.y + whole.z)) * amount - mid * 0.85 * (0.67 - puffs.r);
    s = min(s, (body + 0.036) * mix(2.0, 9.0, loose));
    point.body = 1.0 - (1.0 - smoothstep(-0.026, 0.012, body)) * (1.0 - smoothstep(0.100, 0.150, point.envelope));
    // En las sueltas manda lo dentro que se esta: la orilla, y las pequenas
    // enteras, son jirones que dejan ver el cielo.
    float core = smoothstep(0.0, mix(0.115, 0.17, frail), s);
    point.body = mix(point.body, mix(1.0, core, mix(0.70, 1.0, frail)), loose);
    if (detail < 2 || s <= 0.0) {
        point.crease = clamp(removed / 0.26, 0.0, 1.0);
        point.inside = s - 0.45 * dot(fine_sizes, vec3(1.0)) * ragged;
        return point;
    }
    // Los bultos grandes tuercen a los finos: sin esto se ven bolas iguales.
    vec3 twist = (puffs.gba - 0.5) * 70.0;
    vec4 fine = textureLod(cloud_noise, (p + twist) / kCloudFine, 0.0);
    // Arriba, coliflor; en la base, al reves: hilachas.
    float curl = smoothstep(0.02, 0.18, h) * (1.0 - 0.75 * frail * (1.0 - core));
    vec3 bumps = mix(fine.gba, vec3(1.0) - fine.gba, curl);
    // (En las sueltas, las de 44 m siempre bultos: un resto pequeno quedaba en un
    // aro. 0.43 es lo que quitan de menos de media.)
    bumps.b = mix(bumps.b, 1.0 - fine.a + 0.43 * (1.0 - curl), loose);
    float cut = dot(bumps, fine_sizes) * ragged * mix(1.9, 1.0, point.body);
    s -= cut;
    point.crease = clamp((removed + 2.0 * cut) / 0.31, 0.0, 1.0);
    if (detail < 3 || s <= 0.0) {
        point.inside = s - 0.45 * dot(tiny_sizes, vec3(1.0)) * ragged;
        return point;
    }
    vec4 tiny = textureLod(cloud_noise, (p + twist * 0.21 + (fine.gba - 0.5) * 9.0) / kCloudTiny, 0.0);
    cut = dot(mix(tiny.gba, vec3(1.0) - tiny.gba, curl), tiny_sizes) * ragged;
    point.inside = s - cut;
    point.crease = clamp(point.crease + (cut - 0.0036 * ragged) * 22.0, 0.0, 1.0);
    return point;
}

CloudPoint cloudField(vec3 p, float h, int detail) { return cloudFieldIn(cloudRegions(p), p, h, detail); }

// Un punto (altitud en y) en el espacio de las nubes: se mueve con el viento
// (las cimas van por delante) y su altura se cuenta desde la base de la capa,
// asi que al subir o bajar la capa las nubes suben o bajan enteras.
vec3 cloudSpace(vec3 p, float h) {
    float a = clamp(h, 0.0, 1.0);
    return vec3(p.x + CLOUD_ORIGIN.x + CLOUD_SLANT.x * a * a, p.y - CLOUD_BOTTOM,
                p.z + CLOUD_ORIGIN.y + CLOUD_SLANT.y * a * a);
}

// Un resto suelto lleva mucha menos agua que el cuerpo: se ve a traves de el.
float cloudSolid(CloudPoint point) { return mix(0.05 - 0.035 * cloudLoose(), 1.0, point.body * point.body); }

// Lo mismo para la luz que lo cruza (sombras y luz de dentro): un jiron de los
// cumulos sueltos apenas la quita.
float cloudShade(CloudPoint point) { return mix(1.0, cloudSolid(point), cloudLoose()); }

// Cuanta agua lleva (0..1) a `depth` metros de la superficie, con un borde de
// `width` metros. La base, plana y algo deshecha.
float cloudWater(CloudPoint point, float depth, float h, float width) {
    float above_base = h * (CLOUD_TOP - CLOUD_BOTTOM) - point.lift;
    float edge = mix(max(width, 45.0), width, smoothstep(0.0, 0.22, h)) * mix(5.0, 1.0, point.body);
    return cloudSolid(point) * clamp(depth / edge, 0.0, 1.0) * smoothstep(0.0, 70.0, above_base) * mix(0.5, 1.0, smoothstep(0.0, 0.4, h));
}
