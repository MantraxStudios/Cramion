// Lo que se ve de la escena en un texel del fuego (fire_trace.comp,
// fire_resolve.comp): hasta donde llega su rayo.

#include "depth_position.glsl"

const float kNoLimit = 1.0e9;

vec3 viewOffset(vec2 uv, float depth) {
    return offsetFromDepth(camera.view, camera.projection, uv * 2.0 - 1.0 + camera.jitter.xy, depth);
}

// Distancia (m) a lo mas lejano que se ve en ese texel (kNoLimit si asoma cielo).
float sceneLimit(vec2 uv) {
    vec4 d = textureGather(scene_depth, uv + camera.jitter.xy * 0.5, 0);
    float farthest = max(max(d.x, d.y), max(d.z, d.w));
    if (farthest >= 1.0) return kNoLimit;
    return length(viewOffset(uv, farthest));
}
