// Como se coloca una planta de plant_cull.comp: tamano, giro, ladera, viento y
// lo que la empuja. Lo comparten plant.vert y plant_shadow.vert: la sombra se
// mueve con su planta. Va despues de grass_common.glsl y plant_common.glsl.

struct PlantPose {
    float scale;
    float height;      // m
    float phase;       // del viento
    vec2 turn;         // coseno y seno del giro
    vec2 push;         // lo que la empujan (en alturas)
    float press;       // aplastada
    vec3 ground;       // normal del suelo
};

// `grown`: cuanto queda de su tamano (lo quemado encoge).
PlantPose plantPose(PlantInstance item, float full_height, float grown) {
    vec4 shape = unpackUnorm4x8(item.shape);
    vec4 bent = unpackSnorm4x8(item.push);
    vec4 look = unpackUnorm4x8(item.look);
    PlantPose pose;
    pose.scale = shape.y * shape.y * 4.0 * grown;
    pose.height = max(full_height * pose.scale, 0.02);
    pose.phase = look.x * 6.2831853;
    float yaw = shape.x * 6.2831853;
    pose.turn = vec2(cos(yaw), sin(yaw));
    pose.push = bent.xy * 1.5;
    pose.press = look.w;
    pose.ground = normalize(vec3(bent.z, sqrt(max(1.0 - dot(bent.zw, bent.zw), 0.05)), bent.w));
    return pose;
}

vec3 plantTurned(PlantPose pose, vec3 v) {
    return vec3(v.x * pose.turn.x - v.z * pose.turn.y, v.y, v.x * pose.turn.y + v.z * pose.turn.x);
}

// Un punto de la malla, desde el pie y aun quieto. `give`: GrassPlant.body.x.
vec3 plantPlaced(PlantPose pose, vec3 mesh_position, float give) {
    vec3 p = plantTurned(pose, mesh_position * pose.scale);
    // En ladera, el pie sigue el suelo (lo rastrero y lo caido, del todo) y lo alto sube recto.
    float upright = give > 0.0 ? smoothstep(0.0, 0.35, p.y) : 0.0;
    p.y += -dot(p.xz, pose.ground.xz) / max(pose.ground.y, 0.3) * mix(1.0, 0.35, upright);
    return p;
}

// Y movido por el viento de ese segundo y por lo que lo empuja. `flex` 0..1:
// cuanto cede ese punto; `flutter`: cuanto tiembla su hoja; `give`: cuanto cede
// la planta entera (GrassPlant.body.x: un arbusto pesa, y se mece poco y despacio).
vec3 plantSwayed(PlantPose pose, vec3 p, vec3 base, float flex, float leaf_phase, float flutter, float seconds, float give) {
    if (give <= 0.0) return p;
    // Lo alto se vence con el viento y con el empuje (en arco: al ladearse, baja).
    float height = pose.height;
    float slow = give < 0.6 ? 0.55 : 1.0;
    vec2 lean = (grassWind(base.xz, pose.phase, seconds * slow) * (0.55 * give) + pose.push * min(give * 1.6, 1.0)) * height * flex;
    float drop = dot(lean, lean) / max(height * 1.6, 1e-3);
    p.xz += lean;
    p.y -= min(drop, p.y * 0.5);
    p.y *= 1.0 - pose.press * 0.72 * flex * give * give;
    // El temblor de cada hoja.
    float w = seconds * (5.2 + 2.6 * leaf_phase) + leaf_phase * 37.0;
    p += vec3(sin(w), 0.55 * sin(w * 1.31 + 1.7), cos(w * 0.87)) * (flutter * grass.tip_color.a * 0.006 * flex) * (0.4 + height);
    return p;
}
