// La normal de una luna de vidrio, mirando a la camara. Es una lamina: se ve
// igual por las dos caras. Con su normal map (como skinned.frag): vidrio
// ondulado, escarchado o con gotas. Antes de incluirlo: v_normal, v_tangent,
// normal_map y push.
vec3 glassNormal(vec2 surface_uv, vec3 view_direction) {
    vec3 geometric_normal = normalize(v_normal);
    vec3 normal = geometric_normal;
    vec3 glass_tangent = v_tangent.xyz - geometric_normal * dot(geometric_normal, v_tangent.xyz);
    if (dot(glass_tangent, glass_tangent) > 1e-8) {
        glass_tangent = normalize(glass_tangent);
        vec3 glass_bitangent = cross(geometric_normal, glass_tangent) * (v_tangent.w < 0.0 ? -1.0 : 1.0);
        vec2 xy = texture(normal_map, surface_uv).xy * 2.0 - 1.0;
        vec3 tangent_normal = vec3(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
        float scale = push.material.w;
        tangent_normal.y = scale >= 0.0 ? -tangent_normal.y : tangent_normal.y;
        tangent_normal.xy *= abs(scale);
        normal = normalize(mat3(glass_tangent, glass_bitangent, geometric_normal) * tangent_normal);
    }
    return dot(geometric_normal, view_direction) < 0.0 ? -normal : normal;
}
