#include "CramionCore/ecs/ComponentPresets.h"
#include <CramionFX/core/Vfs.h>

#include "CramionCore/ecs/Reflection.h"
#include "CramionCore/ecs/SceneSerializer.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace cramion::ecs {

using json = nlohmann::json;

namespace {

// Todas las secciones de un volumen: un preset tambien sirve en un volumen
// local (sin "sobrescribir" sus secciones saldrian de los globales).
const char* const kPostOverrides[] = {"override_exposure", "override_tonemapping", "override_bloom",
                                      "override_color",    "override_vignette",    "override_lens",
                                      "override_motion_blur", "override_depth_of_field", "override_light_shafts",
                                      "override_effects"};

ComponentPreset post(const char* name, const char* description, json fields) {
    for (const char* key : kPostOverrides) fields[key] = true;
    ComponentPreset p;
    p.name = name;
    p.component = "PostProcessing";
    p.description = description;
    p.fields = fields.dump();
    p.builtin = true;
    return p;
}

// Los del post-procesado del pipeline PSX (gfx::PsxPostSettings).
bool psxField(const std::string& key) { return key.rfind("psx_", 0) == 0 || key.rfind("override_psx_", 0) == 0; }

ComponentPreset psxPost(const char* name, const char* description, json fields) {
    for (const char* key : {"override_psx_color", "override_psx_image", "override_psx_fade", "override_psx_air"}) fields[key] = true;
    ComponentPreset p;
    p.name = name;
    p.component = "PostProcessing";
    p.description = description;
    p.fields = fields.dump();
    p.builtin = true;
    p.psx = true;
    return p;
}

void psxPresets(std::vector<ComponentPreset>& out) {
    out.push_back(psxPost("PSX: por defecto", "La imagen de la consola sin nada encima", json::object()));
    out.push_back(psxPost("PSX: pueblo con niebla",
                          "Niebla gris y cerrada a pocos metros, colores apagados y algo de ruido: el terror de entonces",
                          {{"psx_own_fog", true}, {"psx_fog_start", 2.0}, {"psx_fog_end", 24.0}, {"psx_fog_sky_color", false},
                           {"psx_fog_color", {0.55, 0.57, 0.58}}, {"psx_saturation", 0.6}, {"psx_contrast", 1.05},
                           {"psx_noise", 0.14}, {"psx_vignette", 0.25}}));
    out.push_back(psxPost("PSX: a oscuras",
                          "Fuera de las luces no se ve nada: niebla negra, casi sin ambiente y verde apagado. Para llevar linterna",
                          {{"psx_own_fog", true}, {"psx_fog_start", 1.0}, {"psx_fog_end", 14.0}, {"psx_fog_sky_color", false},
                           {"psx_fog_color", {0.0, 0.0, 0.0}}, {"psx_ambient", 0.25}, {"psx_saturation", 0.55},
                           {"psx_tint", {0.86, 0.95, 0.88}}, {"psx_noise", 0.2}, {"psx_vignette", 0.55}, {"psx_frame_rate", 20}}));
    out.push_back(psxPost("PSX: cinta de video", "Grabado de la tele: lineas que bailan, color corrido y rayas de la cinta",
                          {{"psx_vhs", 0.75}, {"psx_fringe", 0.6}, {"psx_noise", 0.1}, {"psx_saturation", 0.9}, {"psx_contrast", 0.95}}));
    out.push_back(psxPost("PSX: recuerdo", "Sepia a dos tintas, con resplandor y estela: escenas del pasado",
                          {{"psx_duotone", 0.9}, {"psx_duotone_dark", {0.09, 0.05, 0.03}}, {"psx_duotone_light", {1.0, 0.88, 0.66}},
                           {"psx_bloom", 0.35}, {"psx_bloom_threshold", 0.55}, {"psx_ghosting", 0.45}, {"psx_vignette", 0.5},
                           {"psx_noise", 0.08}}));
    out.push_back(psxPost("PSX: bajo el agua", "La imagen ondea, azul verdosa, y lo lejano se pierde enseguida",
                          {{"psx_wave", 2.5}, {"psx_wave_length", 60.0}, {"psx_wave_speed", 0.35}, {"psx_tint", {0.62, 0.9, 1.0}},
                           {"psx_own_fog", true}, {"psx_fog_start", 0.0}, {"psx_fog_end", 30.0}, {"psx_fog_sky_color", false},
                           {"psx_fog_color", {0.05, 0.22, 0.28}}, {"psx_bloom", 0.25}, {"psx_ghosting", 0.3}}));
    out.push_back(psxPost("PSX: arcade", "Colores vivos y limpios, como la demo de una tienda",
                          {{"psx_saturation", 1.3}, {"psx_contrast", 1.12}, {"psx_brightness", 1.06}}));
    out.push_back(psxPost("PSX: fosforo verde", "Un monitor de una sola tinta", {{"psx_duotone", 1.0}, {"psx_duotone_dark", {0.0, 0.05, 0.02}},
                          {"psx_duotone_light", {0.55, 1.0, 0.45}}, {"psx_contrast", 1.15}, {"psx_bloom", 0.2}, {"psx_interlace", true}}));
}

std::vector<ComponentPreset> postProcessingPresets() {
    std::vector<ComponentPreset> out;
    out.push_back(post("Por defecto", "Los valores de fabrica del motor", json::object()));
    out.push_back(post("Realista", "Fotografico: AgX con look Punchy, aire limpio, poco efecto, motion blur de camara",
                       {{"tonemapper", "AgX Punchy"}, {"auto_exposure", true}, {"exposure_compensation", 0.0},
                        {"bloom", true}, {"bloom_intensity", 0.03}, {"bloom_threshold", 1.0},
                        {"contrast", 1.08}, {"saturation", 1.05}, {"vibrance", 0.15}, {"temperature", 0.0},
                        {"vignette", true}, {"vignette_intensity", 0.18}, {"film_grain", 0.03},
                        {"chromatic_aberration", 0.0}, {"lens_distortion", 0.0}, {"lens_flare", 0.2},
                        {"motion_blur", true}, {"motion_blur_intensity", 0.5}, {"sharpen", 0.25},
                        {"volumetric_light", true}, {"volumetric_density", 0.001}, {"volumetric_anisotropy", 0.7},
                        {"fog_density", 0.0003}, {"fog_height_falloff", 0.1}, {"override_antialiasing", true}}));
    // Todo prendido con valores de camara real: cada efecto sutil para que
    // sume sin notarse como filtro. Aire limpio (visibilidad de kilometros):
    // la bruma densa era lo que dejaba las sombras grises. Es el mas caro.
    json ultra = {{"auto_exposure", true}, {"exposure_compensation", 0.0}, {"min_ev", -5.0}, {"max_ev", 2.5},
                  {"adaptation_speed_up", 2.5}, {"adaptation_speed_down", 0.8}, {"tonemapper", "AgX Punchy"},
                  {"bloom", true}, {"bloom_intensity", 0.03}, {"bloom_threshold", 1.0}, {"bloom_scatter", 1.2},
                  {"contrast", 1.1}, {"saturation", 1.05}, {"vibrance", 0.18}, {"temperature", 0.0},
                  {"vignette", true}, {"vignette_intensity", 0.18}, {"vignette_smoothness", 0.6},
                  {"chromatic_aberration", 0.02}, {"film_grain", 0.025}, {"lens_distortion", 0.0},
                  {"lens_flare", 0.25}, {"motion_blur", true}, {"motion_blur_intensity", 0.5},
                  {"motion_blur_max", 0.04}, {"depth_of_field", true}, {"dof_auto_focus", true},
                  {"dof_aperture", 5.6}, {"dof_focal_length", 35.0}, {"light_shafts", true},
                  {"light_shaft_intensity", 1.0}, {"fxaa", true}, {"sharpen", 0.3},
                  {"ambient_occlusion", true}, {"global_illumination", true}, {"reflections", true},
                  {"contact_shadows", true}, {"contact_shadow_length", 1.0}, {"volumetric_light", true},
                  {"volumetric_density", 0.0008}, {"volumetric_anisotropy", 0.7}, {"fog_density", 0.0002},
                  {"fog_height_falloff", 0.1}, {"lods", true}, {"lod_pixel_error", 0.5},
                  {"override_antialiasing", true}, {"override_performance", true}};
    out.push_back(post("Ultra realista",
                       "Todos los efectos prendidos con valores de camara real: GI, reflejos, SSAO, volumetrica, "
                       "bokeh, motion blur y LODs casi sin error. El mas pesado",
                       ultra));
    // Fotorrealista: el realismo sale de la LUZ, no de un filtro. Sol y cielo
    // de la misma atmosfera (color e intensidad del sol por la transmitancia
    // del aire, como el Atmosphere Sun Light de Unreal), perspectiva aerea
    // (lo lejano se azula y se vela), un ojo que no compensa toda la sombra y
    // AgX sin gradacion encima (contraste, saturacion y temperatura neutros,
    // sin LUT). Bloom con umbral 0 y poco (el velo de una lente de verdad) y
    // la lente casi invisible. La luz fisica apenas cuesta (la perspectiva
    // aerea es analitica y el sol se calcula una vez por frame en la CPU),
    // pero sin la foto HDR se dibujan las nubes volumetricas del Sky.
    // El aire, el de un dia limpio (se ve a ~80 km) y con poco polvo: con el de
    // calima (0,0008 por metro son ~5 km de visibilidad) lo oscuro salia diez
    // veces mas claro que en una foto y la imagen, plana.
    out.push_back(post("Fotorrealista",
                       "Luz fisica: sol y cielo de la misma atmosfera (el color y la fuerza del sol cambian con la "
                       "hora como en la realidad), perspectiva aerea, adaptacion del ojo parcial y AgX sin "
                       "gradacion encima. Pone el cielo fisico en vez de la foto HDR del Sky: si el Sky tiene "
                       "nubes volumetricas, se ven (y cuestan mas que la foto)",
                       {{"auto_exposure", true}, {"exposure_compensation", 0.0}, {"min_ev", -5.0}, {"max_ev", 2.5},
                        {"adaptation_speed_up", 2.5}, {"adaptation_speed_down", 0.8}, {"night_vision", 1.0},
                        {"tonemapper", "AgX Punchy"}, {"bloom", true}, {"bloom_intensity", 0.03},
                        {"bloom_threshold", 0.0}, {"bloom_scatter", 1.0}, {"contrast", 1.0}, {"saturation", 1.0},
                        {"vibrance", 0.0}, {"temperature", 0.0}, {"tint", 0.0}, {"vignette", true},
                        {"vignette_intensity", 0.15}, {"vignette_smoothness", 0.6}, {"chromatic_aberration", 0.0},
                        {"film_grain", 0.015}, {"lens_distortion", 0.0}, {"lens_flare", 0.15}, {"motion_blur", true},
                        {"motion_blur_intensity", 0.5}, {"motion_blur_max", 0.04}, {"light_shafts", true},
                        {"light_shaft_intensity", 0.6}, {"ambient_occlusion", true}, {"global_illumination", true},
                        {"reflections", true}, {"contact_shadows", true}, {"contact_shadow_length", 0.75},
                        {"volumetric_light", true}, {"volumetric_density", 0.00015}, {"volumetric_anisotropy", 0.7},
                        {"fog_density", 0.0}, {"physical_sun", true}, {"physical_sky", true},
                        {"aerial_perspective", 1.0}, {"exposure_adaptation", 0.75}, {"override_physical", true}}));
    out.push_back(post("Cinematografico", "ACES, sombras verdeazuladas y luces calidas, grano, bokeh y destellos",
                       {{"tonemapper", "ACES"}, {"contrast", 1.15}, {"saturation", 0.95}, {"vibrance", 0.15},
                        {"temperature", 8.0}, {"lift", {0.0, 0.012, 0.025}}, {"gain", {1.03, 1.0, 0.95}},
                        {"bloom", true}, {"bloom_intensity", 0.08}, {"vignette", true}, {"vignette_intensity", 0.4},
                        {"film_grain", 0.18}, {"chromatic_aberration", 0.12}, {"lens_distortion", 0.06},
                        {"lens_flare", 0.6}, {"motion_blur", true}, {"motion_blur_intensity", 0.5},
                        {"depth_of_field", true}, {"dof_auto_focus", true}, {"dof_aperture", 2.8},
                        {"dof_focal_length", 50.0}}));
    // Epico: luz de leyenda (paisajes enormes, sol que pega fuerte, sombras
    // que no se van al negro). No es subir el sol: es el CONTRASTE entre el
    // sol y la sombra, colores lavados (saturacion baja, sin vibrance), un
    // bloom ancho solo en lo que de verdad brilla (umbral > 1: antes con
    // umbral 0 brillaba todo), aire con polvo hacia el sol y mucha bruma en
    // la distancia que empieza lejos (lo cercano queda nitido). Exposicion
    // automatica con un rango corto y lenta: la imagen no "respira".
    json epic = {{"tonemapper", "AgX"}, {"auto_exposure", true}, {"exposure_compensation", 0.35},
                 {"min_ev", -3.0}, {"max_ev", 1.5}, {"adaptation_speed_up", 1.0}, {"adaptation_speed_down", 0.6},
                 {"bloom", true}, {"bloom_intensity", 0.09}, {"bloom_threshold", 1.1}, {"bloom_scatter", 1.8},
                 {"bloom_tint", {1.0, 0.96, 0.88}}, {"contrast", 1.12}, {"saturation", 0.82}, {"vibrance", 0.0},
                 {"temperature", 12.0}, {"tint", 2.0}, {"lift", {0.025, 0.028, 0.035}},
                 {"gamma", {1.0, 1.0, 1.0}}, {"gain", {1.04, 1.0, 0.94}}, {"color_filter", {1.0, 1.0, 1.0}},
                 {"vignette", true}, {"vignette_intensity", 0.3}, {"vignette_smoothness", 0.6},
                 {"film_grain", 0.05}, {"chromatic_aberration", 0.0}, {"lens_distortion", 0.0},
                 {"lens_flare", 0.3}, {"light_shafts", true}, {"light_shaft_intensity", 1.4},
                 {"ambient_occlusion", true}, {"global_illumination", true}, {"reflections", true},
                 {"contact_shadows", true}, {"volumetric_light", true}, {"volumetric_density", 0.0035},
                 {"volumetric_anisotropy", 0.78}, {"volumetric_min_distance", 0.0},
                 {"volumetric_max_distance", 120.0}, {"fog_density", 0.0025}, {"fog_height_falloff", 0.02},
                 {"fog_min_distance", 40.0}, {"fog_max_distance", 0.0}};
    out.push_back(post("Epico",
                       "Luz de leyenda: sol fuerte con sombras suaves que no llegan al negro, colores lavados y "
                       "calidos, bloom ancho solo en lo brillante, polvo hacia el sol y bruma en la distancia",
                       epic));
    out.push_back(post("Dia soleado", "Colores vivos, sol con rayos y destellos, contraste alegre",
                       {{"tonemapper", "PBR Neutral"}, {"temperature", 10.0}, {"saturation", 1.15},
                        {"vibrance", 0.3}, {"contrast", 1.1}, {"bloom", true}, {"bloom_intensity", 0.05},
                        {"light_shafts", true}, {"light_shaft_intensity", 1.3}, {"lens_flare", 0.8},
                        {"vignette", true}, {"vignette_intensity", 0.2}, {"fog_density", 0.0012}}));
    out.push_back(post("Atardecer", "Luz calida y dorada, rayos de sol y polvo en el aire",
                       {{"tonemapper", "ACES"}, {"temperature", 35.0}, {"tint", 5.0}, {"saturation", 1.1},
                        {"gain", {1.08, 1.0, 0.9}}, {"bloom", true}, {"bloom_intensity", 0.1},
                        {"light_shafts", true}, {"light_shaft_intensity", 1.6}, {"lens_flare", 1.0},
                        {"volumetric_light", true}, {"volumetric_density", 0.012}, {"vignette", true},
                        {"vignette_intensity", 0.3}}));
    out.push_back(post("Noche de luna", "Azul y apagada, luces que brillan, grano de camara",
                       {{"tonemapper", "ACES"}, {"temperature", -25.0}, {"tint", 5.0}, {"saturation", 0.6},
                        {"contrast", 1.1}, {"exposure_compensation", -0.7}, {"color_filter", {0.85, 0.92, 1.1}},
                        {"bloom", true}, {"bloom_intensity", 0.1}, {"vignette", true}, {"vignette_intensity", 0.45},
                        {"vignette_color", {0.0, 0.01, 0.03}}, {"film_grain", 0.15}}));
    out.push_back(post("Terror", "Desaturado y verdoso, mucha vineta, grano y aberracion, niebla densa",
                       {{"tonemapper", "ACES"}, {"saturation", 0.45}, {"contrast", 1.25}, {"temperature", -10.0},
                        {"tint", -8.0}, {"exposure_compensation", -0.8}, {"vignette", true},
                        {"vignette_intensity", 0.6}, {"vignette_smoothness", 0.35}, {"film_grain", 0.4},
                        {"chromatic_aberration", 0.35}, {"lens_distortion", 0.12}, {"motion_blur", true},
                        {"motion_blur_intensity", 0.7}, {"volumetric_light", true}, {"volumetric_density", 0.035},
                        {"fog_density", 0.01}}));
    out.push_back(post("Tormenta", "Gris y frio, contraste duro y aire cargado",
                       {{"tonemapper", "ACES"}, {"saturation", 0.7}, {"contrast", 1.15}, {"temperature", -12.0},
                        {"exposure_compensation", -0.5}, {"fog_density", 0.006}, {"volumetric_light", true},
                        {"volumetric_density", 0.025}, {"vignette", true}, {"vignette_intensity", 0.4},
                        {"film_grain", 0.1}}));
    out.push_back(post("Invierno", "Frio y limpio, sombras azuladas, algo de bruma",
                       {{"tonemapper", "PBR Neutral"}, {"temperature", -30.0}, {"saturation", 0.8},
                        {"contrast", 1.05}, {"lift", {0.02, 0.03, 0.05}}, {"fog_density", 0.004},
                        {"bloom", true}, {"bloom_intensity", 0.07}}));
    out.push_back(post("Retro (VHS / PSX)", "Sin suavizado, colores saturados, aberracion, grano y lente curvada",
                       {{"fxaa", false}, {"saturation", 1.2}, {"contrast", 1.05}, {"chromatic_aberration", 0.6},
                        {"film_grain", 0.5}, {"vignette", true}, {"vignette_intensity", 0.5}, {"bloom", true},
                        {"bloom_intensity", 0.15}, {"bloom_threshold", 0.5}, {"lens_distortion", 0.2}}));
    out.push_back(post("Blanco y negro", "Pelicula en blanco y negro con contraste y grano",
                       {{"saturation", 0.0}, {"vibrance", 0.0}, {"contrast", 1.3}, {"film_grain", 0.3},
                        {"vignette", true}, {"vignette_intensity", 0.45}}));
    psxPresets(out);
    return out;
}

std::string sanitizeName(const std::string& name) {
    std::string out;
    for (char c : name) {
        const bool bad = c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
                         c == '>' || c == '|';
        out += bad ? '_' : c;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    return out;
}

std::filesystem::path presetFolder(const std::filesystem::path& assets, const std::string& component) {
    return assets / "Presets" / component;
}

}  // namespace

std::vector<ComponentPreset> builtinPresets(const std::string& component) {
    if (component == "PostProcessing") return postProcessingPresets();
    return {};
}

bool readPreset(const std::filesystem::path& file, ComponentPreset& out, std::string* error) {
    vfs::ifstream in(file, std::ios::binary);
    if (!in) {
        if (error) *error = "no se pudo abrir " + file.string();
        return false;
    }
    const json root = json::parse(in, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("fields") || !root["fields"].is_object()) {
        if (error) *error = "preset danado: " + file.string();
        return false;
    }
    out = ComponentPreset{};
    out.component = root.value("component", std::string{});
    out.name = root.value("name", file.stem().string());
    out.description = root.value("description", std::string{});
    out.fields = root["fields"].dump();
    out.file = file;
    return true;
}

std::vector<ComponentPreset> projectPresets(const std::filesystem::path& assets, const std::string& component) {
    std::vector<ComponentPreset> out;
    std::error_code ec;
    const std::filesystem::path folder = presetFolder(assets, component);
    if (!vfs::is_directory(folder, ec)) return out;
    for (const auto& entry : vfs::directory_iterator(folder, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != kPresetExtension) continue;
        ComponentPreset p;
        if (readPreset(entry.path(), p) && (p.component.empty() || p.component == component)) {
            p.component = component;
            out.push_back(std::move(p));
        }
    }
    std::sort(out.begin(), out.end(), [](const ComponentPreset& a, const ComponentPreset& b) { return a.name < b.name; });
    return out;
}

std::vector<ComponentPreset> allPresets(const std::filesystem::path& assets, const std::string& component) {
    std::vector<ComponentPreset> out = builtinPresets(component);
    std::vector<ComponentPreset> mine = projectPresets(assets, component);
    out.insert(out.end(), std::make_move_iterator(mine.begin()), std::make_move_iterator(mine.end()));
    return out;
}

const ComponentPreset* findPreset(const std::vector<ComponentPreset>& presets, const std::string& name) {
    for (const ComponentPreset& p : presets) {
        if (p.name == name) return &p;
    }
    // Sin distinguir mayusculas (MCP, scripts).
    const auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    for (const ComponentPreset& p : presets) {
        if (lower(p.name) == lower(name)) return &p;
    }
    return nullptr;
}

std::vector<std::string> presetExcludedFields(const std::string& component) {
    if (component == "PostProcessing") {
        return {"shape", "priority", "weight", "size", "radius", "blend_distance"};
    }
    if (component == "Light") return {};
    return {};
}

std::filesystem::path savePreset(World& world, Entity entity, const std::string& component, const std::string& name,
                                 const std::filesystem::path& assets, std::string* error) {
    const std::string clean = sanitizeName(name);
    if (clean.empty()) {
        if (error) *error = "el preset necesita un nombre";
        return {};
    }
    const std::string fields_text = componentToJson(world, entity, component);
    json fields = json::parse(fields_text, nullptr, false);
    if (fields.is_discarded() || !fields.is_object()) {
        if (error) *error = "la entidad no tiene " + component;
        return {};
    }
    for (const std::string& key : presetExcludedFields(component)) fields.erase(key);
    json root;
    root["format"] = "CramionPreset";
    root["component"] = component;
    root["name"] = name;
    root["fields"] = std::move(fields);
    const std::filesystem::path folder = presetFolder(assets, component);
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    const std::filesystem::path file = folder / (clean + kPresetExtension);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (error) *error = "no se pudo escribir " + file.string();
        return {};
    }
    out << root.dump(2);
    return file;
}

bool applyPreset(World& world, Entity entity, const ComponentPreset& preset, std::string* error) {
    const ComponentType* type = ComponentRegistry::instance().find(preset.component);
    if (type == nullptr) {
        if (error) *error = "componente desconocido: " + preset.component;
        return false;
    }
    if (!entity.valid()) {
        if (error) *error = "la entidad no existe";
        return false;
    }
    json fields = json::parse(preset.fields, nullptr, false);
    if (fields.is_discarded() || !fields.is_object()) {
        if (error) *error = "preset danado: " + preset.name;
        return false;
    }
    // Lo propio de la entidad se conserva; el resto vuelve a los valores por
    // defecto antes de aplicar el preset.
    for (const std::string& key : presetExcludedFields(preset.component)) fields.erase(key);
    json kept = json::object();
    if (type->has(world, entity.handle())) {
        const json current = json::parse(componentToJson(world, entity, preset.component), nullptr, false);
        if (current.is_object()) {
            for (const std::string& key : presetExcludedFields(preset.component)) {
                if (const auto it = current.find(key); it != current.end()) kept[key] = *it;
            }
            if (preset.component == "PostProcessing") {
                // El post-procesado del otro pipeline, como estaba (tambien con un
                // preset guardado antes de que lo hubiera).
                bool psx = false;
                bool realistic = false;
                for (const auto& item : fields.items()) (psxField(item.key()) ? psx : realistic) = true;
                for (const auto& item : current.items()) {
                    if (psxField(item.key()) ? !psx : !realistic) kept[item.key()] = item.value();
                }
            }
        }
        type->remove(world, entity.handle());
    }
    type->add(world, entity.handle());
    fields.update(kept);
    return componentFromJson(world, entity, preset.component, fields.dump(), error);
}

}  // namespace cramion::ecs
