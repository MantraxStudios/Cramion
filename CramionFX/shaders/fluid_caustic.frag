#version 450

// Liquidos realistas: cuanta luz del sol cae en cada punto (1 = sin liquido):
// el area de la que salieron los rayos entre la que ocupan al llegar.

layout(push_constant) uniform Push { uint side; } push;

layout(location = 0) in vec2 v_origin;
layout(location = 1) in vec3 v_kept;
layout(location = 0) out vec4 out_light;

layout(constant_id = 0) const float kMapSide = 768.0;

void main() {
    vec2 a = dFdx(v_origin);
    vec2 b = dFdy(v_origin);
    float cells = float(push.side) / kMapSide;
    float gathered = abs(a.x * b.y - a.y * b.x) / (cells * cells);
    // (Sin techo, el borde curvado contra una pared junta toda su luz en una raya blanca: el sol no es un punto y la reparte.)
    if (gathered > 1.6) gathered = 1.6 + 1.9 * (1.0 - exp(-(gathered - 1.6) / 1.9));
    out_light = vec4(v_kept * gathered, gathered);
}
