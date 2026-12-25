#include "PropertyInspector.h"

#include "Theme.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <cfloat>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cctype>
#include <algorithm>
#include <filesystem>
#include <vector>

namespace cramion::editor {

namespace {

// Ancho de la columna de etiquetas, como el Inspector de Unity: una parte
// fija del ancho (todas las filas alineadas) con minimo y maximo.
float labelWidth() {
    return std::clamp(ImGui::GetContentRegionAvail().x * 0.40f, 96.0f, 240.0f);
}

// Abreviatura del tipo de asset (la etiqueta pequena del campo).
const char* assetTypeTag(assets::AssetType type) {
    switch (type) {
        case assets::AssetType::Model: return "MDL";
        case assets::AssetType::Environment: return "HDR";
        case assets::AssetType::Scene: return "ESC";
        case assets::AssetType::AnimatorController: return "ANM";
        case assets::AssetType::AnimationClip: return "CLIP";
        case assets::AssetType::Material: return "MAT";
        case assets::AssetType::Prefab: return "PRE";
        case assets::AssetType::RenderTexture: return "RT";
        case assets::AssetType::StateMachine: return "FSM";
        default: return "AST";
    }
}

// Caja de un campo de referencia (asset u objeto): fondo de campo, etiqueta
// del tipo a la izquierda y el nombre. Devuelve si se hizo clic.
bool referenceBox(const char* id, const char* tag, const std::string& text, bool assigned, float width) {
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(std::max(width, 20.0f), h));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 q(p.x + std::max(width, 20.0f), p.y + h);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float rounding = ImGui::GetStyle().FrameRounding;
    draw->AddRectFilled(p, q, hovered ? theme::kBg4 : theme::kBg3, rounding);
    draw->AddRect(p, q, hovered ? theme::kBorderStrong : theme::kBorder, rounding);
    // Etiqueta del tipo.
    const float small_size = theme::smallFontSize();
    ImFont* font = ImGui::GetFont();
    const ImVec2 ts = font->CalcTextSizeA(small_size, FLT_MAX, 0.0f, tag);
    const ImVec2 ta(p.x + 4.0f, p.y + 4.0f);
    const ImVec2 tb(ta.x + ts.x + 8.0f, q.y - 4.0f);
    draw->AddRectFilled(ta, tb, assigned ? theme::kBg5 : theme::kBg2, 2.0f);
    draw->AddText(font, small_size, ImVec2(ta.x + 4.0f, ta.y + (tb.y - ta.y - ts.y) * 0.5f),
                  assigned ? theme::kText : theme::kTextFaint, tag);
    // Nombre (recortado al ancho).
    const float x = tb.x + 6.0f;
    draw->PushClipRect(ImVec2(x, p.y), ImVec2(q.x - 4.0f, q.y), true);
    draw->AddText(ImVec2(x, p.y + ImGui::GetStyle().FramePadding.y), assigned ? theme::kText : theme::kTextDim,
                  text.c_str());
    draw->PopClipRect();
    return pressed;
}

// Boton cuadrado pequeno con un simbolo dibujado (x de vaciar, diana de elegir).
enum class Glyph { Clear, Pick };
bool glyphButton(const char* id, Glyph glyph) {
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(h, h));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + h, p.y + h);
    const float rounding = ImGui::GetStyle().FrameRounding;
    draw->AddRectFilled(p, q, ImGui::IsItemActive() ? theme::kBg5 : (hovered ? theme::kBg4 : theme::kBg3), rounding);
    draw->AddRect(p, q, theme::kBorder, rounding);
    const ImU32 color = hovered ? theme::kText : theme::kTextDim;
    const ImVec2 c(std::floor((p.x + q.x) * 0.5f) + 0.5f, std::floor((p.y + q.y) * 0.5f) + 0.5f);
    const float s = h * 0.18f;
    if (glyph == Glyph::Clear) {
        draw->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), color, 1.5f);
        draw->AddLine(ImVec2(c.x + s, c.y - s), ImVec2(c.x - s, c.y + s), color, 1.5f);
    } else {
        draw->AddCircle(c, s * 1.5f, color, 16, 1.4f);
        draw->AddCircleFilled(c, 1.8f, color, 8);
    }
    return pressed;
}

// --- Campos de texto que son rutas de Assets ---------------------------------
// Los componentes guardan algunas referencias como ruta relativa a Assets
// ("2D/Terreno.crtileset"). Se reconocen por la clave o porque su ayuda habla
// de un archivo de Assets; llevan un boton para buscar el archivo.
struct PathField {
    bool is_path = false;
    std::vector<std::string> exts;  // vacio = cualquier archivo
    const char* hint = "Archivo de Assets";
};

std::string lowerAscii(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string utf8Of(const std::filesystem::path& path) {
    const std::u8string s = path.generic_u8string();
    return std::string(s.begin(), s.end());
}

PathField pathFieldOf(const ecs::Meta& meta) {
    static const std::vector<std::string> kImages = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".hdr"};
    static const std::vector<std::string> kAudio = {".wav", ".ogg", ".mp3", ".flac"};
    static const std::vector<std::string> kVideo = {".mp4", ".m4v", ".mov", ".webm", ".mkv", ".avi", ".wmv"};
    const std::string key = meta.key != nullptr ? meta.key : "";
    const std::string tip = lowerAscii(meta.tooltip != nullptr ? meta.tooltip : "");
    const std::string label = lowerAscii(meta.label != nullptr ? meta.label : "");
    PathField f;
    if (label.rfind("carpeta", 0) == 0) return f;  // carpetas (Voxel/Textures): texto
    if (key == "tileset") {
        f = {true, {".crtileset"}, "Tileset (.crtileset)"};
    } else if (key == "sprite" || key == "texture" || key == "albedo" || key == "normal" || key == "normal_map" ||
               key == "emission_map" || key == "image") {
        f = {true, kImages, "Imagen (PNG, JPG, TGA)"};
    } else if (key == "clip" && (tip.find("video") != std::string::npos || tip.find("vídeo") != std::string::npos ||
                                  label.find("video") != std::string::npos || label.find("vídeo") != std::string::npos)) {
        // VideoPlayer::clip (antes que el audio: su ayuda tambien puede hablar de audio).
        f = {true, kVideo, "Vídeo (MP4, MOV, WEBM, MKV...)"};
    } else if ((key == "clip" && tip.find("audio") != std::string::npos) || key == "audio") {
        f = {true, kAudio, "Audio (WAV, OGG, MP3, FLAC)"};
    } else if (key == "color_lut") {
        // PostProcessing: la LUT 3D de la gradacion (SALIDA).
        f = {true, {".cube"}, "LUT 3D (.cube)"};
    } else if (key == "file" || key == "script") {
        f = {true, {".cpp", ".crgraph"}, "Script de C++ (.cpp) o Visual Script (.crgraph)"};
    } else if (tip.find("assets") != std::string::npos && tip.find("archivo") != std::string::npos) {
        f.is_path = true;
    }
    if (!f.is_path || !f.exts.empty()) return f;
    // Las extensiones que nombra la ayuda (".crterrain"...).
    std::vector<std::string> named;
    for (std::size_t i = tip.find('.'); i != std::string::npos; i = tip.find('.', i + 1)) {
        std::size_t j = i + 1;
        while (j < tip.size() && std::isalnum(static_cast<unsigned char>(tip[j]))) ++j;
        if (j - i >= 3 && (i == 0 || tip[i - 1] == ' ')) named.push_back(tip.substr(i, j - i));
    }
    if (!named.empty()) f.exts = named;
    return f;
}

bool extensionAllowed(const PathField& field, const std::filesystem::path& file) {
    if (field.exts.empty()) return true;
    const std::string ext = lowerAscii(utf8Of(file.extension()));
    return std::find(field.exts.begin(), field.exts.end(), ext) != field.exts.end();
}

// Soltar un archivo del Proyecto en la caja: su ruta relativa a Assets (o "").
std::string acceptDroppedFile(const assets::AssetDatabase* database, const PathField& field) {
    std::string result;
    if (!ImGui::BeginDragDropTarget()) return result;
    std::filesystem::path dropped;
    for (const char* type : {"CRAMION_IMAGE", "CRAMION_SCRIPT", "CRAMION_AUDIO", "CRAMION_VIDEO"}) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(type)) {
            const char* text = static_cast<const char*>(p->Data);
            dropped = std::filesystem::path(std::u8string(text, text + std::strlen(text)).c_str());
        }
    }
    if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kAssetPayload)) {
        AssetPayload asset{};
        std::memcpy(&asset, p->Data, sizeof(asset));
        if (const auto info = database->find(asset.uuid)) dropped = info->path;
    }
    ImGui::EndDragDropTarget();
    if (dropped.empty() || !extensionAllowed(field, dropped)) return result;
    std::error_code ec;
    const std::filesystem::path relative = std::filesystem::relative(dropped, database->root(), ec);
    if (!ec && !relative.empty() && utf8Of(relative).rfind("..", 0) != 0) result = utf8Of(relative);
    return result;
}

// Lista con buscador de los archivos de Assets que valen para el campo.
bool pickFilePopup(const char* id, const std::filesystem::path& root, const PathField& field, std::string& value) {
    if (!ImGui::BeginPopup(id)) return false;
    static std::vector<std::string> files;
    static std::string filter;
    if (ImGui::IsWindowAppearing()) {
        filter.clear();
        files.clear();
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec);
             !ec && it != std::filesystem::recursive_directory_iterator() && files.size() < 20000; it.increment(ec)) {
            const std::filesystem::path& p = it->path();
            if (it->is_directory(ec)) {
                if (utf8Of(p.filename()).rfind('.', 0) == 0) it.disable_recursion_pending();  // .git, .cache...
                continue;
            }
            if (!extensionAllowed(field, p)) continue;
            files.push_back(utf8Of(std::filesystem::relative(p, root, ec)));
        }
        std::sort(files.begin(), files.end());
        ImGui::SetKeyboardFocusHere();
    }
    theme::searchBox("file_filter", filter, "Buscar...", 360.0f);
    const std::string needle = lowerAscii(filter);
    bool changed = false;
    theme::pushSelectionColors();
    if (ImGui::Selectable("Ninguno", value.empty())) {
        value.clear();
        changed = true;
    }
    ImGui::BeginChild("files", ImVec2(360.0f, 320.0f));
    int shown = 0;
    for (const std::string& f : files) {
        if (!needle.empty() && lowerAscii(f).find(needle) == std::string::npos) continue;
        ++shown;
        if (ImGui::Selectable(f.c_str(), f == value)) {
            value = f;
            changed = true;
            ImGui::CloseCurrentPopup();
        }
    }
    if (shown == 0) ImGui::TextDisabled("No hay archivos (%s) en Assets", field.hint);
    ImGui::EndChild();
    ImGui::PopStyleColor(3);
    ImGui::EndPopup();
    return changed;
}

ImU32 axisColor(int axis) {
    const ImU32 colors[4] = {theme::kAxisX, theme::kAxisY, theme::kAxisZ, theme::kTextFaint};
    return colors[axis];
}
constexpr const char* kAxisNames[4] = {"X", "Y", "Z", "W"};

// Lo que muestra un campo con valores distintos (como Unity).
constexpr const char* kMixed = "\xe2\x80\x94";  // "—"

FieldValue makeValue(FieldValue::Kind kind) {
    FieldValue v;
    v.kind = kind;
    return v;
}

}  // namespace

// -----------------------------------------------------------------------------
// Rutas de los campos
// -----------------------------------------------------------------------------

std::string FieldPath::pathOf(const char* key) const {
    std::string path;
    for (const std::string& part : stack_) {
        path += part;
        path += '/';
    }
    path += key != nullptr ? key : "";
    return path;
}

// -----------------------------------------------------------------------------
// Leer los valores de una entidad
// -----------------------------------------------------------------------------

bool CollectFieldsVisitor::beginGroup(const char* label, bool) {
    push(label != nullptr ? label : "");
    return true;
}

bool CollectFieldsVisitor::field(const ecs::Meta& meta, float& value, const ecs::FloatRange&) {
    FieldValue v = makeValue(FieldValue::Kind::Float);
    v.f = value;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::field(const ecs::Meta& meta, int& value, int, int) {
    FieldValue v = makeValue(FieldValue::Kind::Int);
    v.i = value;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::field(const ecs::Meta& meta, bool& value) {
    FieldValue v = makeValue(FieldValue::Kind::Bool);
    v.b = value;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::field(const ecs::Meta& meta, std::string& value) {
    FieldValue v = makeValue(FieldValue::Kind::String);
    v.s = value;
    out_[pathOf(meta.key)] = std::move(v);
    return false;
}

bool CollectFieldsVisitor::field(const ecs::Meta& meta, core::Vec3& value, ecs::Vec3Kind) {
    FieldValue v = makeValue(FieldValue::Kind::Vec3);
    v.v3 = value;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::field(const ecs::Meta& meta, core::Vec2& value, float) {
    FieldValue v = makeValue(FieldValue::Kind::Vec2);
    v.v2 = value;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::enumeration(const ecs::Meta& meta, int& value, std::span<const char* const>) {
    FieldValue v = makeValue(FieldValue::Kind::Enum);
    v.i = value;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::asset(const ecs::Meta& meta, assets::AssetRef& ref, assets::AssetType) {
    FieldValue v = makeValue(FieldValue::Kind::Asset);
    v.asset = ref;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::layerMask(const ecs::Meta& meta, std::uint32_t& mask) {
    FieldValue v = makeValue(FieldValue::Kind::Mask);
    v.mask = mask;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::entity(const ecs::Meta& meta, Uuid& ref) {
    FieldValue v = makeValue(FieldValue::Kind::Entity);
    v.uuid = ref;
    out_[pathOf(meta.key)] = v;
    return false;
}

bool CollectFieldsVisitor::beginList(const ecs::Meta& meta, std::size_t& count) {
    FieldValue v = makeValue(FieldValue::Kind::ListCount);
    v.count = count;
    out_[pathOf(meta.key)] = v;
    push(meta.key);
    return true;
}

bool CollectFieldsVisitor::beginListItem(std::size_t index) {
    push(std::to_string(index));
    return true;
}

// -----------------------------------------------------------------------------
// Copiar un campo a otra entidad
// -----------------------------------------------------------------------------

bool ApplyFieldVisitor::beginGroup(const char* label, bool) {
    push(label != nullptr ? label : "");
    return true;
}

bool ApplyFieldVisitor::field(const ecs::Meta& meta, float& value, const ecs::FloatRange&) {
    if (!matches(meta.key, FieldValue::Kind::Float) || value == value_.f) return false;
    value = value_.f;
    return true;
}

bool ApplyFieldVisitor::field(const ecs::Meta& meta, int& value, int, int) {
    if (!matches(meta.key, FieldValue::Kind::Int) || value == value_.i) return false;
    value = value_.i;
    return true;
}

bool ApplyFieldVisitor::field(const ecs::Meta& meta, bool& value) {
    if (!matches(meta.key, FieldValue::Kind::Bool) || value == value_.b) return false;
    value = value_.b;
    return true;
}

bool ApplyFieldVisitor::field(const ecs::Meta& meta, std::string& value) {
    if (!matches(meta.key, FieldValue::Kind::String) || value == value_.s) return false;
    value = value_.s;
    return true;
}

bool ApplyFieldVisitor::field(const ecs::Meta& meta, core::Vec3& value, ecs::Vec3Kind kind) {
    if (!matches(meta.key, FieldValue::Kind::Vec3)) return false;
    const core::Vec3 before = value;
    if (value_.axes & 1) value.x = value_.v3.x;
    if (value_.axes & 2) value.y = value_.v3.y;
    if (value_.axes & 4) value.z = value_.v3.z;
    if (kind == ecs::Vec3Kind::Direction) {
        const float length = std::sqrt(value.x * value.x + value.y * value.y + value.z * value.z);
        if (length > 1e-5f) value = value * (1.0f / length);
    }
    return value.x != before.x || value.y != before.y || value.z != before.z;
}

bool ApplyFieldVisitor::field(const ecs::Meta& meta, core::Vec2& value, float) {
    if (!matches(meta.key, FieldValue::Kind::Vec2)) return false;
    const core::Vec2 before = value;
    if (value_.axes & 1) value.x = value_.v2.x;
    if (value_.axes & 2) value.y = value_.v2.y;
    return value.x != before.x || value.y != before.y;
}

bool ApplyFieldVisitor::enumeration(const ecs::Meta& meta, int& value, std::span<const char* const> names) {
    if (!matches(meta.key, FieldValue::Kind::Enum) || value == value_.i) return false;
    if (value_.i < 0 || value_.i >= static_cast<int>(names.size())) return false;
    value = value_.i;
    return true;
}

bool ApplyFieldVisitor::asset(const ecs::Meta& meta, assets::AssetRef& ref, assets::AssetType type) {
    if (!matches(meta.key, FieldValue::Kind::Asset) || ref.uuid == value_.asset.uuid) return false;
    ref.uuid = value_.asset.uuid;
    ref.type = type;
    return true;
}

bool ApplyFieldVisitor::layerMask(const ecs::Meta& meta, std::uint32_t& mask) {
    if (!matches(meta.key, FieldValue::Kind::Mask) || mask == value_.mask) return false;
    mask = value_.mask;
    return true;
}

bool ApplyFieldVisitor::entity(const ecs::Meta& meta, Uuid& ref) {
    if (!matches(meta.key, FieldValue::Kind::Entity) || ref == value_.uuid) return false;
    ref = value_.uuid;
    return true;
}

bool ApplyFieldVisitor::beginList(const ecs::Meta& meta, std::size_t& count) {
    const std::string path = pathOf(meta.key);
    if (value_.kind == FieldValue::Kind::ListCount && path == path_) count = value_.count;
    lists_.push_back(path);
    push(meta.key);
    return true;
}

bool ApplyFieldVisitor::beginListItem(std::size_t index) {
    push(std::to_string(index));
    return true;
}

int ApplyFieldVisitor::endList() {
    pop();
    const bool remove = value_.kind == FieldValue::Kind::ListRemove && !lists_.empty() && lists_.back() == path_;
    if (!lists_.empty()) lists_.pop_back();
    return remove ? value_.i : -1;
}

// -----------------------------------------------------------------------------
// Campos distintos
// -----------------------------------------------------------------------------

MixedFields mixedFields(const std::vector<FieldValues>& values) {
    MixedFields mixed;
    if (values.size() < 2) return mixed;
    for (const auto& [path, first] : values[0]) {
        int axes = 0;
        for (std::size_t n = 1; n < values.size(); ++n) {
            const auto it = values[n].find(path);
            if (it == values[n].end()) continue;  // no lo tiene visible
            const FieldValue& other = it->second;
            if (other.kind != first.kind) {
                axes |= 1;
                continue;
            }
            switch (first.kind) {
                case FieldValue::Kind::Float: axes |= first.f != other.f ? 1 : 0; break;
                case FieldValue::Kind::Int:
                case FieldValue::Kind::Enum: axes |= first.i != other.i ? 1 : 0; break;
                case FieldValue::Kind::Bool: axes |= first.b != other.b ? 1 : 0; break;
                case FieldValue::Kind::String: axes |= first.s != other.s ? 1 : 0; break;
                case FieldValue::Kind::Vec3:
                    axes |= (first.v3.x != other.v3.x ? 1 : 0) | (first.v3.y != other.v3.y ? 2 : 0) |
                            (first.v3.z != other.v3.z ? 4 : 0);
                    break;
                case FieldValue::Kind::Vec2:
                    axes |= (first.v2.x != other.v2.x ? 1 : 0) | (first.v2.y != other.v2.y ? 2 : 0);
                    break;
                case FieldValue::Kind::Asset: axes |= !(first.asset.uuid == other.asset.uuid) ? 1 : 0; break;
                case FieldValue::Kind::Mask: axes |= first.mask != other.mask ? 1 : 0; break;
                case FieldValue::Kind::Entity: axes |= !(first.uuid == other.uuid) ? 1 : 0; break;
                case FieldValue::Kind::ListCount: axes |= first.count != other.count ? 1 : 0; break;
                case FieldValue::Kind::ListRemove: break;
            }
        }
        if (axes != 0) mixed[path] = axes;
    }
    return mixed;
}

// -----------------------------------------------------------------------------
// Inspector (ImGui)
// -----------------------------------------------------------------------------

int ImGuiPropertyVisitor::mixed(const char* key) const {
    if (mixed_ == nullptr) return 0;
    const auto it = mixed_->find(pathOf(key));
    return it == mixed_->end() ? 0 : it->second;
}

bool assetFilePicker(const char* id, const std::filesystem::path& assets_root, const std::vector<std::string>& exts,
                     const char* hint, std::string& value) {
    ImGui::PushID(id);
    if (glyphButton("##pick_file", Glyph::Pick)) ImGui::OpenPopup("pick_file");
    ImGui::SetItemTooltip("Buscar en el Proyecto (%s)", hint);
    PathField field;
    field.is_path = true;
    field.exts = exts;
    field.hint = hint;
    const bool changed = pickFilePopup("pick_file", assets_root, field, value);
    ImGui::PopID();
    return changed;
}

std::string lowerText(const char* text) {
    std::string out = text != nullptr ? text : "";
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool FilterMatchVisitor::check(const ecs::Meta& meta) {
    if (!matched_ && (needle_.empty() || lowerText(meta.label).find(needle_) != std::string::npos)) matched_ = true;
    return false;
}

bool ImGuiPropertyVisitor::visible(const ecs::Meta& meta) const {
    if (filter_.empty() || filter_bypass_ > 0) return true;
    return lowerText(meta.label).find(filter_) != std::string::npos;
}

// Etiqueta a la izquierda (gris, blanca al pasar el raton; recortada con
// "..." si no cabe) y control a la derecha. Devuelve true siempre (el
// control va a continuacion con su ID oculto).
bool ImGuiPropertyVisitor::label(const ecs::Meta& meta, bool animatable) {
    const float column = labelWidth();
    const float start_x = ImGui::GetCursorPosX();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    beginKeyframeRow(meta, animatable, pos, ImVec2(pos.x - start_x + column - ImGui::GetStyle().ItemSpacing.x, pos.y + h));
    // Con rombo de clave, el texto le deja sitio.
    const float diamond = key_row_.active && key_row_.state > 0 ? h * 0.7f : 0.0f;
    const float max_w = std::max(column - start_x - ImGui::GetStyle().ItemSpacing.x - diamond, 10.0f);
    ImGui::PushID(meta.key);
    ImGui::Dummy(ImVec2(max_w, h));
    const bool hovered = ImGui::IsItemHovered();
    overrideMark(meta, pos, h);  // cambio propio de prefab: barra azul y su menu
    ImGui::PopID();
    const ImVec2 ts = ImGui::CalcTextSize(meta.label);
    const bool clipped = ts.x > max_w;
    ImGui::PushStyleColor(ImGuiCol_Text, hovered ? theme::kText : theme::kLabel);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), ImVec2(pos.x, pos.y + ImGui::GetStyle().FramePadding.y),
                              ImVec2(pos.x + max_w, pos.y + h), pos.x + max_w, meta.label, nullptr, &ts);
    ImGui::PopStyleColor();
    if ((meta.tooltip != nullptr || clipped) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        if (meta.tooltip != nullptr && clipped) {
            ImGui::SetTooltip("%s\n%s", meta.label, meta.tooltip);
        } else {
            ImGui::SetTooltip("%s", meta.tooltip != nullptr ? meta.tooltip : meta.label);
        }
    }
    ImGui::SameLine(column);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::PushID(meta.key);
    return true;
}

// Cambio propio de prefab: barra azul a la izquierda de la fila (como Unity)
// y, con clic derecho en la etiqueta, Revertir / Aplicar. Solo los campos de
// arriba del componente (los cambios propios se apuntan por campo).
void ImGuiPropertyVisitor::overrideMark(const ecs::Meta& meta, ImVec2 row_min, float h) {
    if (override_hook_ == nullptr || !override_hook_->overridden || !list_paths_.empty()) return;
    if (!override_hook_->overridden(meta.key)) return;
    const bool right_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    const float x = ImGui::GetWindowPos().x + 1.0f;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, row_min.y + 1.0f), ImVec2(x + 3.0f, row_min.y + h - 1.0f),
                                              IM_COL32(95, 170, 255, 255), 1.0f);
    if (right_clicked) ImGui::OpenPopup("##prefab_override");
    if (ImGui::BeginPopup("##prefab_override")) {
        OverrideHook& hook = *override_hook_;
        const auto request = [&](OverrideHook::Action action) {
            hook.action = action;
            hook.field = meta.key;
        };
        ImGui::TextDisabled("%s", hook.in_prefab ? "Diferencia con la base" : "Cambio propio de la instancia");
        ImGui::Separator();
        if (hook.in_prefab) {
            if (ImGui::MenuItem("Revertir al valor de la base")) request(OverrideHook::Action::Revert);
            if (ImGui::MenuItem("Aplicar a la base", nullptr, false, hook.can_apply_base)) request(OverrideHook::Action::ApplyBase);
            ImGui::SetItemTooltip("Escribe este valor en el prefab base (o en el prefab anidado del que viene)");
        } else {
            if (ImGui::MenuItem("Revertir")) request(OverrideHook::Action::Revert);
            if (ImGui::MenuItem("Aplicar al prefab")) request(OverrideHook::Action::Apply);
            if (ImGui::MenuItem("Aplicar a la base", nullptr, false, hook.can_apply_base)) request(OverrideHook::Action::ApplyBase);
            ImGui::SetItemTooltip("Escribe este valor en la base de la variante (o en el prefab anidado del que viene)");
        }
        ImGui::EndPopup();
    }
}

// --- Fotogramas clave (como Blender) ---
// Campo verde si la propiedad esta animada y amarillo si tiene clave en el
// fotograma actual; rombo al final de la etiqueta. Con el raton en la fila,
// I inserta una clave y el clic derecho abre el menu de claves.

namespace {
constexpr ImU32 kAnimatedBg = IM_COL32(56, 98, 56, 255);
constexpr ImU32 kKeyedBg = IM_COL32(122, 112, 36, 255);
constexpr ImU32 kKeyDiamond = IM_COL32(240, 215, 80, 255);
constexpr ImU32 kAnimatedDiamond = IM_COL32(150, 210, 120, 255);

ImU32 brighten(ImU32 c, int amount) {
    const auto ch = [&](int shift) { return std::min(255, static_cast<int>((c >> shift) & 0xFF) + amount); };
    return IM_COL32(ch(IM_COL32_R_SHIFT), ch(IM_COL32_G_SHIFT), ch(IM_COL32_B_SHIFT), 255);
}
}  // namespace

void ImGuiPropertyVisitor::beginKeyframeRow(const ecs::Meta& meta, bool animatable, ImVec2 row_min, ImVec2 label_max) {
    key_row_ = {};
    if (keyframe_hook_ == nullptr || !animatable || !keyframe_hook_->state) return;
    key_row_.active = true;
    key_row_.path = pathOf(meta.key);
    key_row_.state = keyframe_hook_->state(key_row_.path);
    key_row_.row_min = row_min;
    key_row_.label_max = label_max;
    if (key_row_.state > 0) {
        const ImU32 bg = key_row_.state == 2 ? kKeyedBg : kAnimatedBg;
        ImGui::PushStyleColor(ImGuiCol_FrameBg, bg);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, brighten(bg, 22));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, brighten(bg, 40));
        key_row_.colors = 3;
    }
}

void ImGuiPropertyVisitor::endKeyframeRow() {
    if (!key_row_.active) return;
    if (key_row_.colors > 0) ImGui::PopStyleColor(key_row_.colors);
    const float h = ImGui::GetFrameHeight();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (key_row_.state > 0) {
        const float r = h * 0.24f;
        const ImVec2 c(key_row_.label_max.x - r - 2.0f, key_row_.row_min.y + h * 0.5f);
        const ImVec2 pts[4] = {{c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}};
        if (key_row_.state == 2) draw->AddConvexPolyFilled(pts, 4, kKeyDiamond);
        else draw->AddPolyline(pts, 4, kAnimatedDiamond, ImDrawFlags_Closed, 1.5f);
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ImVec2 window_min = ImGui::GetWindowPos();
    const float window_max_x = window_min.x + ImGui::GetWindowWidth();
    const bool row_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                             mouse.y >= key_row_.row_min.y && mouse.y < key_row_.row_min.y + h &&
                             mouse.x >= window_min.x && mouse.x < window_max_x;
    if (row_hovered && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput && !ImGui::GetIO().KeyCtrl &&
        ImGui::IsKeyPressed(ImGuiKey_I, false)) {
        keyframe_hook_->action = ImGui::GetIO().KeyAlt ? KeyframeHook::Action::Delete : KeyframeHook::Action::Insert;
        keyframe_hook_->path = key_row_.path;
    }
    if (row_hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("##keyframe");
    if (ImGui::BeginPopup("##keyframe")) {
        const auto request = [&](KeyframeHook::Action action) {
            keyframe_hook_->action = action;
            keyframe_hook_->path = key_row_.path;
        };
        if (ImGui::MenuItem("Insertar fotograma clave", "I")) request(KeyframeHook::Action::Insert);
        ImGui::BeginDisabled(key_row_.state != 2);
        if (ImGui::MenuItem("Borrar fotograma clave", "Alt+I")) request(KeyframeHook::Action::Delete);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(key_row_.state == 0);
        if (ImGui::MenuItem("Borrar animacion")) request(KeyframeHook::Action::Clear);
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    key_row_ = {};
}

void ImGuiPropertyVisitor::finishItem() {
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        edit_finished_ = true;
    }
    ImGui::PopID();
}

// Varios DragFloat en una fila (x, y, z), cada eje con "—" si es distinto
// entre los objetos seleccionados.
bool ImGuiPropertyVisitor::dragAxes(float* values, int count, float speed, float min, float max,
                                    const char* format, int mixed_axes, int& changed_axes) {
    changed_axes = 0;
    const float full = ImGui::GetContentRegionAvail().x;
    ImGui::GetCurrentContext()->NextItemData.ClearFlags();  // el -1 de label()
    // Cada eje: una pestana de color con su letra (X rojo, Y verde, Z azul)
    // pegada a su campo.
    const float h = ImGui::GetFrameHeight();
    const float tag_w = std::floor(h * 0.78f);
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float each = std::max((full - gap * static_cast<float>(count - 1)) / static_cast<float>(count), tag_w + 20.0f);
    const float rounding = ImGui::GetStyle().FrameRounding;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        if (i > 0) ImGui::SameLine(0.0f, gap);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        draw->AddRectFilled(p, ImVec2(p.x + tag_w, p.y + h), axisColor(std::min(i, 3)), rounding,
                            ImDrawFlags_RoundCornersLeft);
        const ImVec2 ts = ImGui::CalcTextSize(kAxisNames[std::min(i, 3)]);
        draw->AddText(ImVec2(p.x + std::floor((tag_w - ts.x) * 0.5f), p.y + std::floor((h - ts.y) * 0.5f)),
                      IM_COL32(255, 255, 255, 255), kAxisNames[std::min(i, 3)]);
        ImGui::SetCursorScreenPos(ImVec2(p.x + tag_w, p.y));
        ImGui::SetNextItemWidth(each - tag_w);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
        const char* fmt = (mixed_axes >> i) & 1 ? kMixed : format;
        if (ImGui::DragFloat("##a", &values[i], speed, min, max, fmt)) {
            changed = true;
            changed_axes |= 1 << i;
        }
        ImGui::PopStyleVar();
        if (ImGui::IsItemDeactivatedAfterEdit()) edit_finished_ = true;
        ImGui::PopID();
    }
    return changed;
}

// Subgrupo (Bloom, Vineta...): una barra fina con el titulo en seminegrita.
// Con filtro no se dibuja (se ven solo los campos que coinciden).
bool ImGuiPropertyVisitor::beginGroup(const char* text, bool default_open) {
    if (!filter_.empty() && filter_bypass_ == 0) {
        push(text != nullptr ? text : "");
        groups_drawn_.push_back(false);
        ++depth_;
        return true;
    }
    ImGui::PushID(text);
    ImGui::PushStyleColor(ImGuiCol_Header, theme::withAlpha(theme::kText, 9));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, theme::withAlpha(theme::kText, 18));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, theme::withAlpha(theme::kText, 26));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
    if (theme::boldFont() != nullptr) ImGui::PushFont(theme::boldFont(), 0.0f);
    const bool open = ImGui::TreeNodeEx(text, (default_open ? ImGuiTreeNodeFlags_DefaultOpen : 0) |
                                                  ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_Framed |
                                                  ImGuiTreeNodeFlags_FramePadding);
    if (theme::boldFont() != nullptr) ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    if (!open) {
        ImGui::PopID();
        return false;
    }
    push(text != nullptr ? text : "");
    groups_drawn_.push_back(true);
    ++depth_;
    return true;
}

void ImGuiPropertyVisitor::endGroup() {
    const bool drawn = groups_drawn_.empty() || groups_drawn_.back();
    if (!groups_drawn_.empty()) groups_drawn_.pop_back();
    if (drawn) {
        ImGui::TreePop();
        ImGui::PopID();
    }
    pop();
    --depth_;
}

bool ImGuiPropertyVisitor::field(const ecs::Meta& meta, float& value, const ecs::FloatRange& range) {
    if (!visible(meta)) return false;
    const char* format = mixed(meta.key) ? kMixed : range.format;
    label(meta, true);
    bool changed = false;
    const bool limited = range.max > range.min;
    if (range.slider && limited) {
        changed = ImGui::SliderFloat("##v", &value, range.min, range.max, format);
    } else {
        changed = ImGui::DragFloat("##v", &value, range.speed, limited ? range.min : 0.0f,
                                   limited ? range.max : 0.0f, format,
                                   limited ? ImGuiSliderFlags_AlwaysClamp : 0);
    }
    endKeyframeRow();
    finishItem();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Float);
        v.f = value;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::field(const ecs::Meta& meta, int& value, int min, int max) {
    if (!visible(meta)) return false;
    const char* format = mixed(meta.key) ? kMixed : "%d";
    label(meta, true);
    const bool changed = max > min ? ImGui::SliderInt("##v", &value, min, max, format)
                                   : ImGui::DragInt("##v", &value, 0.1f, 0, 0, format);
    endKeyframeRow();
    finishItem();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Int);
        v.i = value;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::field(const ecs::Meta& meta, bool& value) {
    if (!visible(meta)) return false;
    const bool is_mixed = mixed(meta.key) != 0;
    label(meta, true);
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, is_mixed);
    const bool changed = ImGui::Checkbox("##v", &value);
    ImGui::PopItemFlag();
    if (changed) {
        edit_finished_ = true;  // un clic es una accion completa
    }
    endKeyframeRow();
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Bool);
        v.b = value;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::field(const ecs::Meta& meta, std::string& value) {
    if (!visible(meta)) return false;
    const bool is_mixed = mixed(meta.key) != 0;
    label(meta);
    bool changed = false;
    // Rutas de archivos de Assets: la caja (se puede escribir o soltar un
    // archivo del Proyecto) y un boton [◎] que abre la lista para buscarlo.
    const PathField path_field = pathFieldOf(meta);
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    if (path_field.is_path) ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - gap);
    if (is_mixed) {
        // Vacio con "—": lo que se escriba va a todos.
        std::string text;
        if (ImGui::InputTextWithHint("##v", kMixed, &text)) {
            value = text;
            changed = true;
        }
    } else {
        changed = ImGui::InputTextWithHint("##v", path_field.is_path ? path_field.hint : "", &value);
    }
    if (path_field.is_path && database_ != nullptr) {
        if (const std::string dropped = acceptDroppedFile(database_, path_field); !dropped.empty()) {
            value = dropped;
            changed = true;
            edit_finished_ = true;
        }
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) edit_finished_ = true;
    if (path_field.is_path && database_ != nullptr) {
        ImGui::SameLine(0.0f, gap);
        if (glyphButton("##pick_file", Glyph::Pick)) ImGui::OpenPopup("pick_file");
        ImGui::SetItemTooltip("Buscar en el Proyecto (%s)", path_field.hint);
        if (pickFilePopup("pick_file", database_->root(), path_field, value)) {
            changed = true;
            edit_finished_ = true;
        }
    }
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::String);
        v.s = value;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::field(const ecs::Meta& meta, core::Vec3& value, ecs::Vec3Kind kind) {
    if (!visible(meta)) return false;
    const int mixed_axes = mixed(meta.key);
    label(meta, true);
    bool changed = false;
    int axes = 0x7;
    switch (kind) {
        case ecs::Vec3Kind::Color:
        case ecs::Vec3Kind::ColorHdr: {
            ImGuiColorEditFlags flags = ImGuiColorEditFlags_Float;
            if (kind == ecs::Vec3Kind::ColorHdr) flags |= ImGuiColorEditFlags_HDR;
            ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed_axes != 0);
            changed = ImGui::ColorEdit3("##v", &value.x, flags);
            ImGui::PopItemFlag();
            if (ImGui::IsItemDeactivatedAfterEdit()) edit_finished_ = true;
            break;
        }
        case ecs::Vec3Kind::Euler:
            changed = dragAxes(&value.x, 3, 0.5f, 0.0f, 0.0f, "%.1f°", mixed_axes, axes);
            break;
        case ecs::Vec3Kind::Scale:
            changed = dragAxes(&value.x, 3, 0.01f, 0.0f, 0.0f, "%.3f", mixed_axes, axes);
            break;
        case ecs::Vec3Kind::Direction:
            changed = dragAxes(&value.x, 3, 0.01f, -1.0f, 1.0f, "%.3f", mixed_axes, axes);
            if (changed) {
                const float length = std::sqrt(value.x * value.x + value.y * value.y + value.z * value.z);
                if (length > 1e-5f) {
                    value = value * (1.0f / length);
                }
                axes = 0x7;  // normalizar toca los tres
            }
            break;
        case ecs::Vec3Kind::Position:
        default:
            changed = dragAxes(&value.x, 3, 0.02f, 0.0f, 0.0f, "%.3f", mixed_axes, axes);
            break;
    }
    endKeyframeRow();
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Vec3);
        v.v3 = value;
        v.axes = axes;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::field(const ecs::Meta& meta, core::Vec2& value, float speed) {
    if (!visible(meta)) return false;
    const int mixed_axes = mixed(meta.key);
    label(meta, true);
    int axes = 0x3;
    const bool changed = dragAxes(&value.x, 2, speed, 0.0f, 0.0f, "%.3f", mixed_axes, axes);
    endKeyframeRow();
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Vec2);
        v.v2 = value;
        v.axes = axes;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::enumeration(const ecs::Meta& meta, int& value,
                                       std::span<const char* const> names) {
    if (!visible(meta)) return false;
    const bool is_mixed = mixed(meta.key) != 0;
    label(meta, true);
    bool changed = false;
    const char* preview =
        is_mixed ? kMixed
                 : (value >= 0 && value < static_cast<int>(names.size()) ? names[static_cast<std::size_t>(value)] : "?");
    if (ImGui::BeginCombo("##v", preview)) {
        for (int i = 0; i < static_cast<int>(names.size()); ++i) {
            if (ImGui::Selectable(names[static_cast<std::size_t>(i)], !is_mixed && i == value)) {
                value = i;
                changed = true;
                edit_finished_ = true;
            }
        }
        ImGui::EndCombo();
    }
    endKeyframeRow();
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Enum);
        v.i = value;
        record(meta.key, v);
    }
    return changed;
}

// Los botones, seguidos, en las filas que hagan falta.
bool ImGuiPropertyVisitor::choices(const ecs::Meta& meta, int& value, std::span<const char* const> names) {
    if (!visible(meta)) return false;
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool changed = false;
    ImGui::PushID(meta.key);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, theme::kLabel);
    ImGui::TextUnformatted(meta.label);
    ImGui::PopStyleColor();
    if (meta.tooltip != nullptr) ImGui::SetItemTooltip("%s", meta.tooltip);
    for (int i = 0; i < static_cast<int>(names.size()); ++i) {
        const char* name = names[static_cast<std::size_t>(i)];
        const float width = ImGui::CalcTextSize(name).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::GetItemRectMax().x + gap + width <= right) ImGui::SameLine(0.0f, gap);
        if (ImGui::Button(name)) {
            value = i;
            changed = true;
            edit_finished_ = true;
        }
    }
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Enum);
        v.i = value;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::toggleRow(const ecs::Meta& on_meta, bool& on, const ecs::Meta& a_meta, float& a,
                                     const ecs::FloatRange& a_range, const ecs::Meta& b_meta, float& b,
                                     const ecs::FloatRange& b_range) {
    if (!visible(on_meta)) return false;
    bool changed = false;
    label(on_meta);
    ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed(on_meta.key) != 0);
    if (ImGui::Checkbox("##v", &on)) {
        changed = true;
        edit_finished_ = true;
        FieldValue v = makeValue(FieldValue::Kind::Bool);
        v.b = on;
        record(on_meta.key, v);
    }
    ImGui::PopItemFlag();
    ImGui::PopID();
    if (!on) return changed;
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SameLine(0.0f, gap);
    const float width = std::max(std::floor((ImGui::GetContentRegionAvail().x - gap) * 0.5f), 24.0f);
    const auto number = [&](const ecs::Meta& meta, float& value, const ecs::FloatRange& range) {
        ImGui::PushID(meta.key);
        ImGui::SetNextItemWidth(width);
        if (ImGui::DragFloat("##v", &value, range.speed, range.min, range.max, mixed(meta.key) != 0 ? kMixed : range.format,
                             ImGuiSliderFlags_AlwaysClamp)) {
            changed = true;
            FieldValue v = makeValue(FieldValue::Kind::Float);
            v.f = value;
            record(meta.key, v);
        }
        if (meta.tooltip != nullptr) ImGui::SetItemTooltip("%s", meta.tooltip);
        finishItem();
    };
    number(a_meta, a, a_range);
    ImGui::SameLine(0.0f, gap);
    number(b_meta, b, b_range);
    return changed;
}

// Mascara de capas (LayerMask de Unity): el resumen en la caja y una casilla
// por capa con nombre en la lista.
bool ImGuiPropertyVisitor::layerMask(const ecs::Meta& meta, std::uint32_t& mask) {
    if (!visible(meta)) return false;
    const bool is_mixed = mixed(meta.key) != 0;
    label(meta);
    const physics::PhysicsSettings& settings = physics::projectPhysicsSettings();
    std::string preview;
    if (is_mixed) {
        preview = kMixed;
    } else if (mask == 0) {
        preview = "Nada";
    } else if (mask == physics::kAllLayers) {
        preview = "Todo";
    } else {
        int count = 0;
        for (int i = 0; i < physics::kLayerCount; ++i) {
            if ((mask & physics::layerBit(i)) == 0) continue;
            if (++count <= 3) preview += (preview.empty() ? "" : ", ") + settings.layerLabel(i);
        }
        if (count > 3) preview = "Mixta (" + std::to_string(count) + " capas)";
    }
    bool changed = false;
    if (ImGui::BeginCombo("##v", preview.c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable("Nada", mask == 0)) {
            mask = 0;
            changed = true;
        }
        if (ImGui::Selectable("Todo", mask == physics::kAllLayers)) {
            mask = physics::kAllLayers;
            changed = true;
        }
        ImGui::Separator();
        for (int i = 0; i < physics::kLayerCount; ++i) {
            // Las capas sin nombre solo aparecen si ya estan marcadas.
            if (settings.layer_names[static_cast<std::size_t>(i)].empty() && (mask & physics::layerBit(i)) == 0) {
                continue;
            }
            bool on = (mask & physics::layerBit(i)) != 0;
            const std::string item = std::to_string(i) + ": " + settings.layerLabel(i);
            if (ImGui::Checkbox(item.c_str(), &on)) {
                mask = on ? (mask | physics::layerBit(i)) : (mask & ~physics::layerBit(i));
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (changed) edit_finished_ = true;
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Mask);
        v.mask = mask;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::entity(const ecs::Meta& meta, Uuid& ref) {
    if (!visible(meta)) return false;
    const bool is_mixed = mixed(meta.key) != 0;
    label(meta);
    bool changed = false;
    std::string text = is_mixed ? std::string(kMixed) : "Ninguno (objeto)";
    if (ref.valid() && !is_mixed) {
        const ecs::Entity e = world_ != nullptr ? world_->find(ref) : ecs::Entity{};
        text = e.valid() ? e.name() : "(no encontrado)";
    }
    const float clear_width = ImGui::GetFrameHeight();
    const float width = std::max(ImGui::GetContentRegionAvail().x - clear_width - 4.0f, 20.0f);
    if (referenceBox("##entity", "OBJ", text, ref.valid() && !is_mixed, width)) ImGui::OpenPopup("pick_entity");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("Arrastra un objeto desde la Jerarquia o haz clic para elegirlo");
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kEntityPayload)) {
            Uuid dropped{};
            std::memcpy(&dropped, payload->Data, sizeof(Uuid));
            ref = dropped;
            changed = true;
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopup("pick_entity")) {
        static std::string filter;
        if (ImGui::IsWindowAppearing()) {
            filter.clear();
            ImGui::SetKeyboardFocusHere();
        }
        theme::searchBox("entity_filter", filter, "Buscar...", 260.0f);
        if (ImGui::Selectable("Ninguno", !ref.valid())) {
            ref = Uuid{};
            changed = true;
        }
        if (world_ != nullptr) {
            std::string needle = filter;
            std::transform(needle.begin(), needle.end(), needle.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            ImGui::BeginChild("list", ImVec2(260.0f, 260.0f));
            world_->forEachDepthFirst([&](ecs::Entity e) {
                std::string name = e.name();
                std::string low = name;
                std::transform(low.begin(), low.end(), low.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (!needle.empty() && low.find(needle) == std::string::npos) return;
                ImGui::PushID(static_cast<int>(entt::to_integral(e.handle())));
                if (ImGui::Selectable(name.c_str(), e.uuid() == ref)) {
                    ref = e.uuid();
                    changed = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            });
            ImGui::EndChild();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine(0.0f, 4.0f);
    if (glyphButton("##clear", Glyph::Clear) && (ref.valid() || is_mixed)) {
        ref = Uuid{};
        changed = true;
    }
    ImGui::SetItemTooltip("Vaciar");
    if (changed) edit_finished_ = true;
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Entity);
        v.uuid = ref;
        record(meta.key, v);
    }
    return changed;
}

bool ImGuiPropertyVisitor::beginList(const ecs::Meta& meta, std::size_t& count) {
    const bool is_mixed = mixed(meta.key) != 0;
    const std::string path = pathOf(meta.key);
    ImGui::PushID(meta.key);
    // Con filtro: la lista sale entera si su nombre coincide; si no, nada.
    if (!filter_.empty() && filter_bypass_ == 0 && !visible(meta)) {
        lists_.push_back(ListState{});
        list_paths_.push_back(path);
        push(meta.key);
        return true;
    }
    char header[128];
    if (is_mixed) {
        std::snprintf(header, sizeof(header), "%s (%s)", meta.label, kMixed);
    } else {
        std::snprintf(header, sizeof(header), "%s (%zu)", meta.label, count);
    }
    ListState state;
    if (!filter_.empty()) {
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        state.bypass = true;
        ++filter_bypass_;
    }
    state.open = ImGui::TreeNodeEx("##list", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding |
                                                 ImGuiTreeNodeFlags_AllowOverlap,
                                   "%s", header);
    if (meta.tooltip != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", meta.tooltip);
    }
    ImGui::SameLine(std::max(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - ImGui::GetFrameHeight(), 0.0f));
    if (ImGui::SmallButton("+")) {
        ++count;
        edit_finished_ = true;
        FieldValue v = makeValue(FieldValue::Kind::ListCount);
        v.count = count;
        recordPath(path, v);
    }
    ImGui::SetItemTooltip("Añadir");
    lists_.push_back(state);
    list_paths_.push_back(path);
    push(meta.key);
    return true;
}

bool ImGuiPropertyVisitor::beginListItem(std::size_t index) {
    if (lists_.empty() || !lists_.back().open) return false;
    ImGui::PushID(static_cast<int>(index));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("#%zu", index);
    ImGui::SameLine(std::max(ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - ImGui::GetFrameHeight(), 0.0f));
    if (ImGui::SmallButton("x")) {
        lists_.back().remove = static_cast<int>(index);
        edit_finished_ = true;
        FieldValue v = makeValue(FieldValue::Kind::ListRemove);
        v.i = static_cast<int>(index);
        if (!list_paths_.empty()) recordPath(list_paths_.back(), v);
    }
    ImGui::SetItemTooltip("Quitar");
    ImGui::Indent(8.0f);
    push(std::to_string(index));
    return true;
}

void ImGuiPropertyVisitor::endListItem() {
    ImGui::Unindent(8.0f);
    ImGui::Separator();
    ImGui::PopID();
    pop();
}

int ImGuiPropertyVisitor::endList() {
    if (lists_.empty()) return -1;
    const ListState state = lists_.back();
    lists_.pop_back();
    if (!list_paths_.empty()) list_paths_.pop_back();
    pop();
    if (state.bypass && filter_bypass_ > 0) --filter_bypass_;
    if (state.open) ImGui::TreePop();
    ImGui::PopID();
    return state.remove;
}

// Campo de asset: nombre del asset en una caja (como el "Object field" de
// Unity), acepta soltar un asset del tipo correcto y tiene un boton para
// vaciarlo.
bool ImGuiPropertyVisitor::asset(const ecs::Meta& meta, assets::AssetRef& ref,
                                 assets::AssetType type) {
    if (!visible(meta)) return false;
    const bool is_mixed = mixed(meta.key) != 0;
    label(meta);
    bool changed = false;

    std::string text = "Ninguno (" + std::string(assets::assetTypeName(type)) + ")";
    if (is_mixed) {
        text = kMixed;
    } else if (ref.valid()) {
        const auto info = database_ != nullptr ? database_->find(ref.uuid) : std::nullopt;
        text = info ? info->name : "Falta (" + ref.uuid.toString().substr(0, 8) + ")";
    }
    // [TIPO nombre........] [◎] [x]: la caja acepta soltar, la diana abre la
    // lista de assets de ese tipo y la x lo vacia.
    const float button = ImGui::GetFrameHeight();
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const float box_width = ImGui::GetContentRegionAvail().x - (button + gap) * 2.0f;
    referenceBox("##asset", assetTypeTag(type), text, ref.valid() && !is_mixed, box_width);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        if (ref.valid() && !is_mixed) {
            ImGui::SetTooltip("%s\nUUID %s", text.c_str(), ref.uuid.toString().c_str());
        } else {
            ImGui::SetTooltip("Arrastra aquí un asset (%s) desde el Proyecto", assets::assetTypeName(type));
        }
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            AssetPayload dropped{};
            std::memcpy(&dropped, payload->Data, sizeof(dropped));
            if (dropped.type == type) {
                ref.uuid = dropped.uuid;
                ref.type = type;
                changed = true;
                edit_finished_ = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SameLine(0.0f, gap);
    if (glyphButton("##pick", Glyph::Pick)) ImGui::OpenPopup("pick_asset");
    ImGui::SetItemTooltip("Elegir %s", assets::assetTypeName(type));
    if (ImGui::BeginPopup("pick_asset")) {
        static std::string filter;
        if (ImGui::IsWindowAppearing()) {
            filter.clear();
            ImGui::SetKeyboardFocusHere();
        }
        theme::searchBox("asset_filter", filter, "Buscar...", 280.0f);
        const std::string needle = lowerText(filter.c_str());
        theme::pushSelectionColors();
        if (ImGui::Selectable("Ninguno", !ref.valid())) {
            ref.uuid = {};
            changed = true;
            edit_finished_ = true;
        }
        ImGui::BeginChild("list", ImVec2(280.0f, 280.0f));
        int shown = 0;
        if (database_ != nullptr) {
            for (const assets::AssetInfo& info : database_->all()) {
                if (info.type != type) continue;
                if (!needle.empty() && lowerText(info.name.c_str()).find(needle) == std::string::npos) continue;
                ++shown;
                ImGui::PushID(info.uuid.toString().c_str());
                if (ImGui::Selectable(info.name.c_str(), ref.valid() && info.uuid == ref.uuid)) {
                    ref.uuid = info.uuid;
                    ref.type = type;
                    changed = true;
                    edit_finished_ = true;
                    ImGui::CloseCurrentPopup();
                }
                if (!info.path.empty()) ImGui::SetItemTooltip("%s", info.path.generic_string().c_str());
                ImGui::PopID();
            }
        }
        if (shown == 0) ImGui::TextDisabled("No hay assets de este tipo");
        ImGui::EndChild();
        ImGui::PopStyleColor(3);
        ImGui::EndPopup();
    }
    ImGui::SameLine(0.0f, gap);
    if (glyphButton("##clear", Glyph::Clear) && (ref.valid() || is_mixed)) {
        ref.uuid = {};
        changed = true;
        edit_finished_ = true;
    }
    ImGui::SetItemTooltip("Vaciar");
    ImGui::PopID();
    if (changed) {
        FieldValue v = makeValue(FieldValue::Kind::Asset);
        v.asset = ref;
        record(meta.key, v);
    }
    return changed;
}

}  // namespace cramion::editor
