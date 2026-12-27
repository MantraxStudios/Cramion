#version 450
#extension GL_GOOGLE_include_directive : require

// Iluminacion del pipeline PSX (LightingPass::psxPipeline): solo psxMain() de
// lighting_body.glsl. Como en lighting_unlit.frag, el resto ni se compila.
#define CRAMION_LIGHTING_MOBILE 1
#define CRAMION_LIGHTING_PSX 1
#include "lighting_body.glsl"
