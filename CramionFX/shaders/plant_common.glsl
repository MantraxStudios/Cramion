// Plantas entre la hierba (TerrainGrass.cpp): los buffers que comparten
// plant_cull.comp, plant_sort.comp y plant.vert. Va despues de
// grass_common.glsl. Los numeros, los de asset::PlantGenerator.

const uint kPlantKinds = 16u;
const uint kPlantVariants = 3u;
const uint kPlantLods = 3u;
const uint kPlantDraws = kPlantKinds * kPlantVariants * kPlantLods;  // 144: tipo x forma x nivel

// Una planta visible este frame: 32 bytes.
struct PlantInstance {
    vec3 position;  // el pie (mundo)
    uint ids;       // dibujo (8 bits), especie de este terreno (8)
    uint shape;     // unorm8: giro, raiz de escala / 4, sequedad, tono
    uint push;      // snorm8: empuje x, z (en alturas / 1.5) y normal del suelo x, z
    uint look;      // unorm8: fase del viento, frondosa, altura del cesped / 2 m, aplastada
    uint light;     // unorm8: sol que le dejan las matas de alrededor / 1.5
};

struct PlantDrawCommand {
    uint index_count;
    uint instance_count;
    uint first_index;
    int vertex_offset;
    uint first_instance;
};
