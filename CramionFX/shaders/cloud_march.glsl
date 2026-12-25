// La marcha de un rayo por las nubes y su luz (cloud_trace.comp, cloud_dome.comp).
//
// Fuera de la nube el campo dice cuanto falta hasta la superficie y se avanza
// eso de un salto. Al entrar se vuelve al punto exacto en que se cruza la
// superficie y desde ahi los tramos crecen: la cara que se ve sale igual de
// nitida a 300 m que a 10 km, sin bandas y casi sin ruido.
//
// Antes de incluirlo: cloud_density.glsl, ibl_common.glsl (sky_lut),
//   aerial_perspective.glsl y
//   CLOUD_TO_LIGHT (vec3), CLOUD_LIGHT (vec3: radiancia del sol o la luna en el
//   suelo), CLOUD_LIGHT_LOW y CLOUD_LIGHT_HIGH (la misma en la base y en la cima),
//   CLOUD_DENSITY, CLOUD_STEPS (int), CLOUD_FLASH (vec4: rayo).

const float kEarthRadius = 6360000.0;
const float kCloudReach = 62000.0;      // m: hasta donde se trazan
const float kCloudFade = 30000.0;       // m: desde donde se deshacen en la bruma
const float kCloudExtinction = 0.045;   // 1/m con densidad 1: dentro se ve a unos 50 m
const float kCloudHaze = 42000.0;       // m: el aire que las funde con el cielo
const float kCloudOpaque = 0.05;        // por debajo de esto ya no se ve nada detras
const int kCloudMaxSteps = 160;
const float kCloudBeyond = 1800.0;      // m: con el sol bajo, la nube que se supone tras el ultimo tramo hacia la luz
#ifdef CRAMION_COMPAT
// Moviles: los mismos metros hacia la luz con menos tramos.
const int kCloudLightSteps = 5;
const float kCloudLightGrow = 2.8;
#else
const int kCloudLightSteps = 7;
const float kCloudLightGrow = 1.9;
#endif

struct CloudRay {
    vec3 origin;
    vec3 direction;
    float limit;   // m: hasta la superficie que se ve (kNoLimit = cielo)
    float pixel;   // lo que mide un texel a 1 m de distancia
    float jitter;  // 0..1: donde empieza el primer tramo
};

struct CloudView {
    vec3 light;           // la que ponen las nubes (ya por su opacidad)
    float transmittance;  // lo que dejan ver
    float front;          // m: donde empiezan
    float mean;           // m: distancia media de lo que se ve de ellas
};

#ifdef CLOUD_DEBUG
int cloud_steps_used = 0;
#endif

CloudView emptyClouds() { return CloudView(vec3(0.0), 1.0, kNoLimit, kNoLimit); }

// Tramo del rayo dentro de la capa, que sigue la curva de la Tierra: la altura
// a t metros es origen.y + direccion.y t + curve t^2 (con length(p) - radio, en
// 32 bits saltaba medio metro).
bool cloudSpan(vec3 origin, vec3 direction, out float enter, out float leave, out float curve) {
    float y = origin.y;
    float dy = direction.y;
    float bottom = CLOUD_BOTTOM;
    float top = CLOUD_TOP;
    curve = (1.0 - dy * dy) / (2.0 * (kEarthRadius + max(y, 0.0)));
    enter = 0.0;
    leave = 0.0;
    if (y < bottom) {
        // Desde abajo: hacia el suelo no hay capa.
        if (dy < 0.0 && dy * dy > 4.0 * curve * max(y, 0.0)) return false;
        enter = 2.0 * (bottom - y) / max(dy + sqrt(dy * dy + 4.0 * curve * (bottom - y)), 1e-6);
        leave = 2.0 * (top - y) / max(dy + sqrt(dy * dy + 4.0 * curve * (top - y)), 1e-6);
    } else {
        float reach_top = dy * dy + 4.0 * curve * (top - y);
        if (reach_top < 0.0) return false;
        float root = sqrt(reach_top);
        if (y > top) {
            if (dy >= 0.0) return false;
            enter = 2.0 * (y - top) / (-dy + root);
        }
        leave = dy >= 0.0 ? 2.0 * (top - y) / max(dy + root, 1e-6) : (-dy + root) / max(2.0 * curve, 1e-12);
        float reach_base = dy * dy - 4.0 * curve * (y - bottom);
        if (dy < 0.0 && reach_base >= 0.0) leave = min(leave, 2.0 * (y - bottom) / (-dy + sqrt(reach_base)));
    }
    leave = min(leave, kCloudReach);
    return enter < leave;
}

// --- Fase de las gotas (Jendersie y d'Eon 2023, gotas de 8 micras) ---
float cloudHg(float c, float g) {
    float g2 = g * g;
    return (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * g * c, 1e-4), 1.5);
}
float cloudDraine(float c, float g, float a) {
    float g2 = g * g;
    return cloudHg(c, g) * (1.0 + a * c * c) / (1.0 + a * (1.0 + 2.0 * g2) / 3.0);
}
float cloudPhase(float c) {
    const float d = 8.0;
    float g_hg = exp(-0.0990567 / (d - 1.67154));
    float g_d = exp(-2.20679 / (d + 3.91029) - 0.428934);
    float alpha = exp(3.62489 - 8.29288 / (d + 5.52825));
    float w_d = exp(-0.599085 / (d - 0.641583) - 0.665888);
    // El pico de frente, acotado: es mas estrecho que un texel.
    return mix(min(cloudHg(c, g_hg), 60.0), cloudDraine(c, g_d, alpha), w_d);
}

// Profundidad optica entre un punto y la luz. Los tramos se doblan: los
// primeros ven las grietas de al lado y los ultimos la torre que hace sombra.
float cloudLightDepth(vec3 p, float first, int detail, vec4 regions) {
    float thick = CLOUD_TOP - CLOUD_BOTTOM;
    float depth = 0.0;
    float t = 0.0;
    float dt = first;
    // Con el sol bajo la luz cruza la capa casi tumbada y los tramos no llegan a
    // salir de ella: si acaban dentro de una nube, sigue habiendo nube. (Si no, la
    // panza de una capa cerrada salia al sol.)
    float low_sun = 1.0 - smoothstep(0.10, 0.34, CLOUD_TO_LIGHT.y);
    float beyond = 0.0;
    for (int i = 0; i < kCloudLightSteps; ++i) {
        vec3 q = p + CLOUD_TO_LIGHT * (t + dt * 0.5);
        float h = (q.y - CLOUD_BOTTOM) / thick;
        if (h >= 1.0 || h <= 0.0) {
            beyond = 0.0;
            break;
        }
        vec3 at = cloudSpace(q, h);
        if (t + dt * 0.5 > 300.0) regions = cloudRegions(at);
        CloudPoint point = cloudFieldIn(regions, at, h, i < 2 ? detail : (i < 4 ? min(detail, 2) : 1));
        // La parte del tramo que cae dentro: con todo o nada, la sombra de un
        // tramo largo sale a manchas. Y se apaga al salir por la cima (si no,
        // una raya horizontal donde el ultimo tramo deja la capa).
        float filled = clamp(point.inside / (point.slope * dt) + 0.5, 0.0, 1.0) *
                       clamp((1.0 - h) * thick / (0.5 * dt * max(CLOUD_TO_LIGHT.y, 0.05)), 0.0, 1.0);
        filled *= cloudShade(point);
        depth += filled * mix(0.5, 1.0, smoothstep(0.0, 0.4, h)) * dt;
        beyond = filled * clamp((1.0 - h) * thick / max(CLOUD_TO_LIGHT.y, 0.05) - 0.5 * dt, 0.0, kCloudBeyond);
        t += dt;
        dt *= kCloudLightGrow;
    }
    return (depth + 0.5 * beyond * low_sun) * kCloudExtinction * CLOUD_DENSITY;
}

// Cuanta nube tiene un punto justo encima (0 nada .. 1 tapado): el cielo solo
// llega a la parte de arriba de cada bulto. Es lo que da relieve a la cara en
// sombra, que el sol no toca.
float cloudCover(vec3 p, float reach, vec4 regions) {
    vec3 q = p + vec3(0.0, reach, 0.0) + CLOUD_TO_LIGHT * (0.35 * reach);
    float h = (q.y - CLOUD_BOTTOM) / (CLOUD_TOP - CLOUD_BOTTOM);
    if (h >= 1.0 || h <= 0.0) return 0.0;
    CloudPoint point = cloudFieldIn(regions, cloudSpace(q, h), h, 2);
    return smoothstep(-0.9, 1.1, point.inside / (point.slope * reach));
}

CloudView marchClouds(CloudRay ray) {
    CloudView view = emptyClouds();
    float enter;
    float leave;
    float curve;
    if (!cloudSpan(ray.origin, ray.direction, enter, leave, curve)) return view;
    leave = min(leave, ray.limit);
    if (enter >= leave) return view;

    float bottom = CLOUD_BOTTOM;
    float thick = CLOUD_TOP - CLOUD_BOTTOM;
    vec3 to_light = CLOUD_TO_LIGHT;
    float cos_angle = dot(ray.direction, to_light);
    // Un rebote, unos pocos (la fase se va abriendo) y muchos.
    float phase_one = cloudPhase(cos_angle);
    float phase_few = mix(cloudHg(cos_angle, 0.55), cloudHg(cos_angle, -0.2), 0.35);
    float phase_many = mix(cloudHg(cos_angle, 0.25), 1.0, 0.5);
    vec3 sky = skyAverage();
    // El suelo que las ilumina por debajo esta en parte a su sombra, y de lejos
    // tira a gris (campo, mar y roca juntos).
    vec3 ground = groundRadiance(CLOUD_LIGHT, to_light) * mix(1.0, 0.4, CLOUD_COVERAGE);
    ground = mix(ground, vec3(dot(ground, vec3(0.2126, 0.7152, 0.0722))), 0.6);

    int steps = clamp(CLOUD_STEPS, 8, kCloudMaxSteps);
    float quality = float(kCloudMaxSteps) / float(steps);
    float free_path = 1.0 / (kCloudExtinction * max(CLOUD_DENSITY, 0.05));

    float transmittance = 1.0;
    vec3 light = vec3(0.0);
    float weighted = 0.0;
    float weight = 0.0;
    float front = -1.0;

    bool inside = false;
    int run = 0;              // tramos seguidos dentro de la nube
    float outside_t = -1.0;   // el ultimo punto en el aire y su campo
    float outside_s = 0.0;
    float hit_t = -1.0;       // un punto que se sabe dentro de la nube que se acaba de encontrar
    vec4 regions = vec4(0.0);
    float regions_t = -1.0e9;  // donde se leyeron
    float t = enter;
    for (int i = 0; i < steps && t < leave && transmittance > kCloudOpaque; ++i) {
#ifdef CLOUD_DEBUG
        cloud_steps_used = i + 1;
#endif
        float texel = t * ray.pixel;
        // Los pasos que quedan dan para llegar hasta el final: un rayo que roza
        // una nube cercana no deja sin trazar las de detras.
        float spent = float(i) / float(steps);
        // (Junto a la camara, dentro de la capa, mas cortos: con los de lejos cada
        // rayo encontraba el borde a una distancia y al volar se veia una trama.)
        float fine = max(texel * 1.6, mix(4.0, 12.0, clamp(t / 400.0, 0.0, 1.0))) * quality * (1.0 + 2.0 * spent);
        // Largos ya: cada rayo los suyos (si no, los vecinos los dan a la vez y
        // las nubes del fondo salen a rayas).
        float forced = (leave - t) / float(steps - i) * smoothstep(0.35, 0.85, spent);
        if (forced > fine) fine = max(fine, forced * (0.55 + 0.9 * fract(ray.jitter + 0.61803399 * float(i))));
        if (i == 0) t += fine * ray.jitter * (enter > 0.0 ? 1.0 : 0.6);
        // Dentro, el tramo crece desde la superficie (mas cuanto menos falta por
        // ver); se mira en su centro.
        float dt = inside ? clamp(max(texel, 0.28 * free_path) * exp2(0.5 * float(run)), 4.0, max(fine, free_path * mix(3.0, 1.0, transmittance))) : 0.0;
        // Con los ultimos pasos se acaba la nube en la que se esta: un rayo que
        // se queda a medias deja ver el cielo a traves (un punto oscuro).
        int left = steps - i;
        if (inside && left < 9) dt = max(dt, 4.0 * free_path / float(left));
        dt = min(dt, leave - t);
        float at = t + dt * 0.5;
        vec3 p = ray.origin + ray.direction * at;
        p.y += curve * at * at;
        float h = (p.y - bottom) / thick;
        if (h <= 0.0 || h >= 1.0) {
            t += max(dt, fine);
            continue;
        }
        int detail = at < 2600.0 ? 3 : 2;
        vec3 q = cloudSpace(p, h);
        if (abs(at - regions_t) > 60.0) {
            regions = cloudRegions(q);
            regions_t = at;
        }
        CloudPoint point = cloudFieldIn(regions, q, h, detail);
        float s = point.inside;
        if (s <= 0.0) {
            inside = false;
            run = 0;
            outside_t = at;
            outside_s = s;
            t = at + clamp(point.envelope <= 0.0 ? -point.envelope * 900.0 : -s * (520.0 + 700.0 * spent), fine, 2500.0);
            // Buscando donde empieza la nube: no mas alla de lo que ya es nube.
            if (hit_t > at) t = min(t, hit_t);
            continue;
        }
        if (!inside) {
            // De vuelta a donde se cruzo la superficie. Tras un paso largo, por
            // partes: la recta entre los dos puntos no dice donde esta.
            if (outside_t >= 0.0) {
                float crossing = mix(outside_t, at, clamp(-outside_s / max(s - outside_s, 1e-6), 0.02, 0.98));
                if (at - outside_t > 3.0 * max(texel, 12.0) && hit_t != at && left > 14) {
                    hit_t = at;
                    t = crossing;
                    continue;
                }
                t = crossing;
            }
            hit_t = -1.0;
            inside = true;
            run = 0;
            if (front < 0.0) front = t;
            continue;
        }
        float depth_inside = s / point.slope;  // m hasta la superficie, mas o menos
        float water = cloudWater(point, depth_inside, h, max(11.0, texel * 0.7));
        float extinction = water * kCloudExtinction * CLOUD_DENSITY;
        float step_transmittance = exp(-extinction * dt);
        float absorbed = transmittance * (1.0 - step_transmittance);
        if (absorbed > 0.002) {
            float tau = cloudLightDepth(p, clamp(texel * 1.2, 7.0, 30.0), detail, regions);
            float one = phase_one * exp(-tau) * 0.55;
            float few = 0.60 * phase_few * exp(-0.30 * tau) + 0.34 * phase_many * exp(-0.09 * tau);
            float many = 0.30 / (1.0 + 0.10 * tau);
            // En la piel de la nube la luz aun no ha rebotado: las grietas y
            // los bordes, algo mas oscuros que el interior.
            float buried = 1.0 - exp(-tau - depth_inside * 0.012);
            float energy = one + (few + many) * mix(0.62, 1.0, buried);
            // El cielo desde arriba (lo que queda de nube encima) y el suelo
            // desde abajo.
            float above = max(point.envelope, 0.0) * 1.6 * thick * kCloudExtinction * CLOUD_DENSITY;
            float below = h * thick * kCloudExtinction * CLOUD_DENSITY;
            vec3 ambient = sky * (mix(0.95, 1.5, h) / (1.0 + 0.12 * above) + 0.38) + ground * 0.24 / (1.0 + 0.08 * below);
            ambient *= mix(0.55, 1.0, exp(-depth_inside * 0.0035));
            // Los huecos entre bultos ven menos cielo: es lo que da relieve a
            // la cara en sombra y a la panza.
            float open = 1.0 - smoothstep(0.30, 1.0, point.crease);
            float cover = cloudCover(p, clamp(texel * 6.0, 60.0, 160.0), regions);
            ambient *= mix(0.55, 1.12, open) * mix(1.22, 0.55, cover);
            energy *= mix(0.80, 1.06, open) * mix(1.08, 0.84, cover);
            vec3 here = mix(CLOUD_LIGHT_LOW, CLOUD_LIGHT_HIGH, h) * energy + ambient;
            if (CLOUD_FLASH.w > 0.0) {
                // Rayo: la nube se ilumina por dentro alrededor de la descarga.
                float d = distance(p, vec3(CLOUD_FLASH.x, bottom + 300.0, CLOUD_FLASH.z));
                here += vec3(0.75, 0.8, 1.0) * CLOUD_FLASH.w * (exp(-d / 1400.0) * 6.0 + 0.35);
            }
            light += here * absorbed;
            weighted += at * absorbed;
            weight += absorbed;
        }
        transmittance *= step_transmittance;
        t += dt;
        ++run;
    }
    if (weight <= 1e-4) return view;
    view.mean = weighted / weight;
    if (transmittance <= kCloudOpaque) {
        // Lo poco que quedaba por recorrer, como lo ya visto.
        light /= 1.0 - transmittance;
        transmittance = 0.0;
    }
    // Las del fondo se funden con la bruma, sin una linea donde se acaban.
    float shown = 1.0 - smoothstep(kCloudFade, kCloudReach * 0.94, view.mean);
    if (shown <= 0.0) return emptyClouds();
    light *= shown;
    transmittance = 1.0 - (1.0 - transmittance) * shown;
    view.front = max(front, 0.0);
    view.light = light;
    view.transmittance = transmittance;
    return view;
}

// El aire entre quien mira y la nube: lejos se funde con el cielo de esa
// direccion (hacia abajo, con el del horizonte).
void cloudHaze(inout CloudView view, vec3 origin, vec3 direction, float aerial) {
    float opacity = 1.0 - view.transmittance;
    if (opacity <= 0.0) return;
    vec3 air = vec3(exp(-view.mean / kCloudHaze));
    if (aerial > 0.0) air *= aerialTransmittance(origin.y, view.mean, direction, aerial);
    vec3 behind = skySample(direction.y > 0.03 ? direction : aerialSkyDirection(direction));
    view.light = view.light * air + behind * (vec3(1.0) - air) * opacity;
}
