#ifndef CRAMION_DEPTH_POSITION_GLSL
#define CRAMION_DEPTH_POSITION_GLSL

// Punto del mundo que se ve en un pixel, medido DESDE LA CAMARA (ejes del
// mundo, sin sumar su posicion). `ndc` = -1..1, `depth` = la del G-buffer.
//
// Por que no con la inversa de la camara entera (view_projection): esa cuenta
// resta numeros del tamano de la distancia al origen del mundo y divide por
// uno muy pequeno. A 2,5 km del origen (hasta ahi deja llegar el origen
// flotante) una pared a 30 m caia hasta 18 cm fuera de su sitio, y en cada
// frame hacia un lado, porque el jitter cambia el redondeo. Los rayos salian de
// dentro de la pared y se quedaba negra. Aqui todo son distancias a la camara:
// lo que mide el mundo no entra en la cuenta. La misma forma que viewFromDepth
// en lighting_body.glsl: vale para perspectiva, ortografica, VR (centro
// desplazado) y con jitter.
vec3 offsetFromDepth(mat4 view, mat4 projection, vec2 ndc, float depth) {
    float z = (projection[3][2] - depth * projection[3][3]) / (depth * projection[2][3] - projection[2][2]);
    float w = projection[2][3] * z + projection[3][3];
    vec3 p = vec3((ndc.x * w - projection[2][0] * z - projection[3][0]) / projection[0][0],
                  (ndc.y * w - projection[2][1] * z - projection[3][1]) / projection[1][1], z);
    // La vista es una rotacion y una traslacion: su inversa, la traspuesta.
    return transpose(mat3(view)) * p;
}

#endif
