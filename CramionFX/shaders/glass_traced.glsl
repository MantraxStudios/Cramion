// Que vidrio lleva el reflejo trazado por rayos (glass_surface.frag lo guarda y
// glass.frag lo lee: tienen que decidir lo mismo).

// Vidrio de ventana: casi liso (un poco de polvo y ondulacion).
const float kGlassRoughness = 0.04;
const int kShadingTransmission = 5;  // disney_brdf.glsl: modelos 0-4, este es del vidrio
const float kTracedGlassRoughness = 0.3;

// `material_roughness`: la del material, que solo cuenta con el modelo
// "Transmision".
float glassRoughness(uint pick_id, float material_roughness) {
    return int(pick_id & 0xFu) == kShadingTransmission ? clamp(material_roughness, 0.02, 1.0) : kGlassRoughness;
}
