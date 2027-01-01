#include "CramionFX/asset/Model.h"
#include "CramionFX/asset/Dds.h"
#include "CramionFX/asset/MobileTextures.h"
#include "CramionFX/asset/ModelCache.h"
#include "CramionFX/asset/ObjLoader.h"
#include "CramionFX/asset/TextureCompression.h"
#include "UfbxLoader.h"
#include <CramionFX/core/Vfs.h>

#include <assimp/IOStream.hpp>
#include <assimp/IOSystem.hpp>
#include <assimp/Importer.hpp>
#include <assimp/ProgressHandler.hpp>
#include <assimp/config.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <mutex>
#include <cctype>
#include <chrono>
#include <cmath>
#include <utility>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace cramion::asset {
namespace {

// Cargador de FBX y formas de mezcla (CVars de CramionCore).
std::atomic<FbxLoader> g_fbx_loader{FbxLoader::Assimp};
std::atomic<bool> g_import_blend_shapes{true};
std::atomic<bool> g_import_blend_shape_meshes{false};

bool isFbx(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".fbx";
}

bool useUfbx(const std::filesystem::path& path) {
    return g_fbx_loader.load() == FbxLoader::Ufbx && isFbx(path);
}

// Un modelo de origen (FBX, glTF, OBJ...) dentro del paquete del juego
// exportado (3.1, modo directo): assimp lo lee, con sus .bin y texturas de al
// lado, por la capa virtual (vfs) en vez de abrir archivos del disco.
class VfsIoStream final : public Assimp::IOStream {
public:
    explicit VfsIoStream(std::vector<char> data) : data_(std::move(data)) {}
    size_t Read(void* buffer, size_t size, size_t count) override {
        if (size == 0 || count == 0) return 0;
        const size_t items = std::min(count, (data_.size() - at_) / size);
        std::memcpy(buffer, data_.data() + at_, items * size);
        at_ += items * size;
        return items;
    }
    size_t Write(const void*, size_t, size_t) override { return 0; }
    aiReturn Seek(size_t offset, aiOrigin origin) override {
        const size_t base = origin == aiOrigin_SET ? 0 : origin == aiOrigin_CUR ? at_ : data_.size();
        if (offset > data_.size() - std::min(base, data_.size())) return aiReturn_FAILURE;
        at_ = base + offset;
        return aiReturn_SUCCESS;
    }
    size_t Tell() const override { return at_; }
    size_t FileSize() const override { return data_.size(); }
    void Flush() override {}

private:
    std::vector<char> data_;
    size_t at_ = 0;
};

class VfsIoSystem final : public Assimp::IOSystem {
public:
    bool Exists(const char* file) const override { return vfs::is_regular_file(fromAssimp(file)); }
    char getOsSeparator() const override { return '/'; }
    Assimp::IOStream* Open(const char* file, const char* mode) override {
        if (mode != nullptr && (std::strchr(mode, 'w') != nullptr || std::strchr(mode, 'a') != nullptr)) return nullptr;
        std::vector<char> data;
        if (!vfs::readFile(fromAssimp(file), data)) return nullptr;
        return new VfsIoStream(std::move(data));
    }
    void Close(Assimp::IOStream* stream) override { delete stream; }

private:
    static std::filesystem::path fromAssimp(const char* file) {
        const std::string text = file != nullptr ? file : "";
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }
};

// Antes de importer.ReadFile: solo lo que sale del paquete cambia de lector
// (el editor y lo que esta en disco siguen con el de assimp).
void readThroughVfs(Assimp::Importer& importer, const std::filesystem::path& path) {
    if (vfs::packed(path)) importer.SetIOHandler(new VfsIoSystem());
}

using core::Mat4;
using core::Quat;
using core::Vec2;
using core::Vec3;
using core::Vec4;

// Assimp guarda las matrices por filas (a1..a4 es la primera fila); Mat4 va
// por columnas, igual que GLSL.
Mat4 toMat4(const aiMatrix4x4& a) {
    Mat4 m{};
    m.m[0][0] = a.a1; m.m[1][0] = a.a2; m.m[2][0] = a.a3; m.m[3][0] = a.a4;
    m.m[0][1] = a.b1; m.m[1][1] = a.b2; m.m[2][1] = a.b3; m.m[3][1] = a.b4;
    m.m[0][2] = a.c1; m.m[1][2] = a.c2; m.m[2][2] = a.c3; m.m[3][2] = a.c4;
    m.m[0][3] = a.d1; m.m[1][3] = a.d2; m.m[2][3] = a.d3; m.m[3][3] = a.d4;
    return m;
}

Vec3 toVec3(const aiVector3D& v) {
    return {v.x, v.y, v.z};
}

Quat toQuat(const aiQuaternion& q) {
    return {q.x, q.y, q.z, q.w};
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

// Decodifica una imagen comprimida (PNG, JPG, TGA...) a RGBA8.
bool decodeImage(const std::uint8_t* data, std::size_t size, TextureData& out) {
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(data, static_cast<int>(size), &width, &height,
                                            &channels, STBI_rgb_alpha);
    if (pixels == nullptr) {
        return false;
    }

    out.width = static_cast<std::uint32_t>(width);
    out.height = static_cast<std::uint32_t>(height);
    out.format = TextureFormat::Rgba8;
    out.mip_levels = 1;
    out.pixels.assign(pixels, pixels + static_cast<std::size_t>(width) * height * 4);
    stbi_image_free(pixels);
    return true;
}

// Lee el archivo entero de una vez. Leerlo byte a byte con
// istreambuf_iterator era casi dos ordenes de magnitud mas lento: con las
// ~1 GB de texturas de Bistro, la carga pasaba de minutos.
bool readFile(const std::filesystem::path& path, std::vector<std::uint8_t>& bytes) {
    vfs::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return false;
    }
    const std::streamsize size = file.tellg();
    if (size <= 0) {
        return false;
    }
    bytes.resize(static_cast<std::size_t>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), size);
    return static_cast<bool>(file);
}

// Convierte la escena de assimp al formato del motor.
class Converter {
public:
    // `static_scene`: los nodos ya estan horneados en los vertices
    // (PreTransformVertices). Los huesos de las mallas se ignoran: todo queda
    // en un unico hueso identidad, y el renderizador puede descartar cada
    // submalla por separado. (Algunos FBX de escenarios, como Bistro, traen
    // mallas con huesos aunque nada se anime.)
    // `fbx`: el archivo es FBX (los pesos por defecto de sus formas, abajo).
    Converter(const aiScene& scene, std::filesystem::path directory, ModelData& out,
              bool static_scene, bool fbx = false)
        : scene_(scene), directory_(std::move(directory)), out_(out),
          static_scene_(static_scene), fbx_(fbx) {}

    void run() {
        addNode(scene_.mRootNode, -1);
        addMaterials();
        addMeshes(scene_.mRootNode);
        if (!static_scene_) {
            addAnimations();
        }
    }

    // Formas de mezcla de assimp (aiMesh::mAnimMeshes: glTF y FBX). Las
    // posiciones vienen absolutas: el delta es la resta con la base.
    void addBlendShapes(const aiMesh& mesh, std::uint32_t base_vertex) {
        if (static_scene_ || !importBlendShapes()) return;
        for (unsigned int a = 0; a < mesh.mNumAnimMeshes; ++a) {
            const aiAnimMesh* anim = mesh.mAnimMeshes[a];
            if (anim == nullptr || anim->mVertices == nullptr || anim->mNumVertices != mesh.mNumVertices) continue;
            std::string name = anim->mName.C_Str();
            if (name.empty()) name = std::string(mesh.mName.C_Str()) + "." + std::to_string(a);
            const auto [it, inserted] = shape_index_.try_emplace(name, static_cast<std::uint32_t>(out_.blend_shapes.size()));
            if (inserted) {
                BlendShape shape{};
                shape.name = name;
                // En FBX assimp da peso 1 a los canales de un solo destino (y su
                // DeformPercent solo a los de varios): el de un canal casi siempre
                // es 0 (la cara neutra), y con 1 todas las formas se verian
                // enteras. Asi que ahi 1 cuenta como 0 (ufbx lee el DeformPercent).
                shape.default_weight = fbx_ && anim->mWeight >= 1.0f ? 0.0f : anim->mWeight;
                out_.blend_shapes.push_back(std::move(shape));
            }
            mesh_shape_[{&mesh, a}] = it->second;
            BlendShape& shape = out_.blend_shapes[it->second];
            const bool normals = anim->mNormals != nullptr && mesh.mNormals != nullptr;
            for (unsigned int v = 0; v < mesh.mNumVertices; ++v) {
                const Vec3 delta = toVec3(anim->mVertices[v] - mesh.mVertices[v]);
                const Vec3 normal = normals ? toVec3(anim->mNormals[v] - mesh.mNormals[v]) : Vec3{0.0f, 0.0f, 0.0f};
                if (core::dot(delta, delta) == 0.0f && core::dot(normal, normal) == 0.0f) continue;
                if (normals && shape.normal_deltas.size() < shape.position_deltas.size()) {
                    shape.normal_deltas.resize(shape.position_deltas.size(), Vec3{0.0f, 0.0f, 0.0f});
                }
                shape.vertices.push_back(base_vertex + v);
                shape.position_deltas.push_back(delta);
                if (normals || !shape.normal_deltas.empty()) shape.normal_deltas.push_back(normal);
            }
        }
    }

private:
    // --- Jerarquia ---------------------------------------------------------

    void addNode(const aiNode* node, std::int32_t parent) {
        const auto index = static_cast<std::int32_t>(out_.nodes.size());
        out_.nodes.push_back(Node{node->mName.C_Str(), parent, toMat4(node->mTransformation)});
        node_index_.try_emplace(node->mName.C_Str(), index);
        node_pointer_index_[node] = index;

        for (unsigned int i = 0; i < node->mNumChildren; ++i) {
            addNode(node->mChildren[i], index);
        }
    }

    std::int32_t findNode(const aiString& name) const {
        const auto it = node_index_.find(name.C_Str());
        return (it != node_index_.end()) ? it->second : -1;
    }

    // --- Huesos ------------------------------------------------------------

    // Los huesos se comparten entre mallas por nombre: el mismo "mixamorig:Hips"
    // de la malla del cuerpo y de la de los ojos es un unico hueso. Pero cada
    // malla trae su propia matriz de enlace (offset): en muchos FBX de 3ds Max
    // (armaduras, armas y cuerpo exportados con poses de enlace distintas) el
    // mismo hueso tiene offsets diferentes segun la malla. Compartir el primero
    // deforma las demas, asi que un offset distinto crea otra entrada del hueso
    // que apunta al mismo nodo (el Animator mueve nodos, no entradas).
    std::uint32_t boneFor(const aiBone& bone) {
        const Mat4 offset = toMat4(bone.mOffsetMatrix);
        const auto [first, last] = bone_index_.equal_range(bone.mName.C_Str());
        for (auto it = first; it != last; ++it) {
            if (sameMatrix(out_.bones[it->second].offset, offset)) {
                return it->second;
            }
        }

        const std::int32_t node = findNode(bone.mName);
        if (node < 0) {
            std::cerr << "[Modelo] Hueso sin nodo en la jerarquia: " << bone.mName.C_Str() << "\n";
        }

        const auto index = static_cast<std::uint32_t>(out_.bones.size());
        out_.bones.push_back(Bone{bone.mName.C_Str(), node, offset});
        bone_index_.emplace(bone.mName.C_Str(), index);
        return index;
    }

    // Igualdad con tolerancia relativa (los offsets vienen en cm en muchos FBX).
    static bool sameMatrix(const Mat4& a, const Mat4& b) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) {
                const float x = a.m[c][r];
                const float y = b.m[c][r];
                if (std::abs(x - y) > 1e-4f * std::max(1.0f, std::max(std::abs(x), std::abs(y)))) {
                    return false;
                }
            }
        }
        return true;
    }

    // Las mallas rigidas (sin huesos) se tratan como si tuvieran un unico
    // hueso: el nodo que las contiene, con offset identidad. Asi todo el
    // modelo pasa por el mismo shader y los nodos animados las mueven igual.
    std::uint32_t nodeBone(std::int32_t node) {
        const auto it = node_bone_index_.find(node);
        if (it != node_bone_index_.end()) {
            return it->second;
        }

        const auto index = static_cast<std::uint32_t>(out_.bones.size());
        out_.bones.push_back(Bone{out_.nodes[static_cast<std::size_t>(node)].name, node,
                                  Mat4::identity()});
        node_bone_index_.emplace(node, index);
        return index;
    }

    // --- Mallas ------------------------------------------------------------

    void addMeshes(const aiNode* node) {
        const std::int32_t node_index = node_pointer_index_.at(node);
        for (unsigned int i = 0; i < node->mNumMeshes; ++i) {
            addMesh(*scene_.mMeshes[node->mMeshes[i]], node->mMeshes[i], node_index);
        }
        for (unsigned int i = 0; i < node->mNumChildren; ++i) {
            addMeshes(node->mChildren[i]);
        }
    }

    void addMesh(const aiMesh& mesh, unsigned int mesh_index, std::int32_t node) {
        if ((mesh.mPrimitiveTypes & aiPrimitiveType_TRIANGLE) == 0) {
            return;  // Puntos o lineas sueltas: no son superficie.
        }
        // Una malla con esqueleto no depende del nodo que la referencia; si
        // aparece en varios nodos se dibujaria dos veces en el mismo sitio.
        const bool skinned = mesh.HasBones() && !static_scene_;
        if (skinned && !skinned_meshes_done_.insert(mesh_index).second) {
            return;
        }

        const auto base_vertex = static_cast<std::uint32_t>(out_.vertices.size());
        // Escenario horneado: las transformaciones ya estan en los vertices,
        // asi que todas las mallas van al hueso de la raiz (uno solo).
        const std::uint32_t fallback_bone = nodeBone(static_scene_ ? 0 : node);

        // --- Vertices ---
        for (unsigned int v = 0; v < mesh.mNumVertices; ++v) {
            SkinnedVertex vertex{};
            vertex.position = toVec3(mesh.mVertices[v]);
            vertex.normal = mesh.HasNormals() ? toVec3(mesh.mNormals[v]) : Vec3{0.0f, 1.0f, 0.0f};
            if (mesh.HasTextureCoords(0)) {
                vertex.uv = Vec2{mesh.mTextureCoords[0][v].x, mesh.mTextureCoords[0][v].y};
            }
            if (mesh.HasTangentsAndBitangents()) {
                // El signo de w dice si la bitangente de assimp coincide con
                // cross(normal, tangente) o va al reves (UV en espejo).
                const Vec3 tangent = toVec3(mesh.mTangents[v]);
                const Vec3 bitangent = toVec3(mesh.mBitangents[v]);
                const float handedness =
                    core::dot(core::cross(vertex.normal, tangent), bitangent) < 0.0f ? -1.0f
                                                                                     : 1.0f;
                vertex.tangent = core::Vec4{tangent.x, tangent.y, tangent.z, handedness};
            }
            out_.vertices.push_back(vertex);
        }

        // --- Color de vertice (COLOR_0) ---
        // Vacio mientras ninguna malla lo traiga; desde la primera que lo
        // trae, uno por vertice (blanco en las que no).
        if (mesh.HasVertexColors(0) || !out_.vertex_colors.empty()) {
            std::vector<std::uint32_t>& colors = out_.vertex_colors.mut();
            colors.resize(base_vertex, 0xFFFFFFFFu);
            colors.reserve(base_vertex + mesh.mNumVertices);
            const auto byte = [](float c) {
                return static_cast<std::uint32_t>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            for (unsigned int v = 0; v < mesh.mNumVertices; ++v) {
                if (!mesh.HasVertexColors(0)) {
                    colors.push_back(0xFFFFFFFFu);
                    continue;
                }
                const aiColor4D& c = mesh.mColors[0][v];
                colors.push_back(byte(c.r) | (byte(c.g) << 8) | (byte(c.b) << 16) | (byte(c.a) << 24));
            }
        }

        // --- Influencias ---
        // Se quedan las cuatro de mas peso (LimitBoneWeights ya lo garantiza,
        // pero no cuesta nada ser robusto) y se normalizan a suma 1.
        if (skinned) {
            for (unsigned int b = 0; b < mesh.mNumBones; ++b) {
                const aiBone& bone = *mesh.mBones[b];
                const std::uint32_t bone_index = boneFor(bone);

                for (unsigned int w = 0; w < bone.mNumWeights; ++w) {
                    const aiVertexWeight& weight = bone.mWeights[w];
                    if (weight.mVertexId >= mesh.mNumVertices || weight.mWeight <= 0.0f) {
                        continue;
                    }
                    addInfluence(out_.vertices[base_vertex + weight.mVertexId], bone_index,
                                 weight.mWeight);
                }
            }
        }

        for (unsigned int v = 0; v < mesh.mNumVertices; ++v) {
            SkinnedVertex& vertex = out_.vertices[base_vertex + v];
            float sum = 0.0f;
            for (float weight : vertex.weights) {
                sum += weight;
            }

            if (sum <= 0.0f) {
                // Malla rigida, o vertice que el artista dejo sin pintar.
                vertex.joints[0] = fallback_bone;
                vertex.weights[0] = 1.0f;
                continue;
            }
            for (float& weight : vertex.weights) {
                weight /= sum;
            }
        }

        // --- Indices ---
        SubMesh submesh{};
        submesh.first_index = static_cast<std::uint32_t>(out_.indices.size());
        submesh.material = std::min(mesh.mMaterialIndex,
                                    static_cast<unsigned int>(out_.materials.size() - 1));
        submesh.node = node;

        for (unsigned int f = 0; f < mesh.mNumFaces; ++f) {
            const aiFace& face = mesh.mFaces[f];
            if (face.mNumIndices != 3) {
                continue;
            }
            for (unsigned int k = 0; k < 3; ++k) {
                out_.indices.push_back(base_vertex + face.mIndices[k]);
            }
        }

        submesh.index_count = static_cast<std::uint32_t>(out_.indices.size()) - submesh.first_index;
        if (submesh.index_count > 0) {
            out_.submeshes.push_back(submesh);
        }
        addBlendShapes(mesh, base_vertex);
    }

    static void addInfluence(SkinnedVertex& vertex, std::uint32_t bone, float weight) {
        // Hueco libre o, si no lo hay, el de menos peso si este pesa mas.
        std::size_t slot = 0;
        for (std::size_t i = 1; i < kMaxBoneInfluences; ++i) {
            if (vertex.weights[i] < vertex.weights[slot]) {
                slot = i;
            }
        }
        if (weight > vertex.weights[slot]) {
            vertex.joints[slot] = bone;
            vertex.weights[slot] = weight;
        }
    }

    // --- Materiales y texturas ---------------------------------------------

    void addMaterials() {
        for (unsigned int i = 0; i < scene_.mNumMaterials; ++i) {
            const aiMaterial& material = *scene_.mMaterials[i];

            MaterialData data{};
            data.name = material.GetName().C_Str();
            data.albedo_texture =
                loadTexture(material, {aiTextureType_BASE_COLOR, aiTextureType_DIFFUSE});
            data.metallic_roughness_texture =
                loadTexture(material, {aiTextureType_GLTF_METALLIC_ROUGHNESS,
                                       aiTextureType_METALNESS, aiTextureType_DIFFUSE_ROUGHNESS});
            bool orca_specular = false;
            if (data.metallic_roughness_texture < 0) {
                data.metallic_roughness_texture = loadOrcaSpecular(material);
                orca_specular = data.metallic_roughness_texture >= 0;
            }
            data.normal_texture = loadTexture(material, {aiTextureType_NORMALS});
            if (data.normal_texture < 0) {
                data.normal_texture = loadNormalFromBump(material);
            }
            // glTF guarda la oclusion como LIGHTMAP en assimp.
            data.occlusion_texture =
                loadTexture(material, {aiTextureType_LIGHTMAP, aiTextureType_AMBIENT_OCCLUSION});
            data.emissive_texture = loadTexture(material, {aiTextureType_EMISSIVE});
            // El rojo del mapa ORCA no se usa como oclusion: en Bistro vale 0
            // en todas las texturas, y tomarlo apagaba todo el ambiente (cielo,
            // GI y reflejos): las zonas en sombra quedaban negras.

            float factor = 0.0f;
            if (material.Get(AI_MATKEY_METALLIC_FACTOR, factor) == AI_SUCCESS) {
                data.metallic = factor;
            }
            if (material.Get(AI_MATKEY_ROUGHNESS_FACTOR, factor) == AI_SUCCESS) {
                data.roughness = factor;
            } else if (orca_specular) {
                // La textura manda: factores neutros.
                data.roughness = 1.0f;
                data.metallic = 1.0f;
            } else {
                data.roughness = roughnessFromPhong(material);
            }
            aiColor3D emissive{0.0f, 0.0f, 0.0f};
            if (material.Get(AI_MATKEY_COLOR_EMISSIVE, emissive) == AI_SUCCESS) {
                data.emissive = Vec3{emissive.r, emissive.g, emissive.b};
            }
            // Una textura emisiva sin factor (FBX) se toma a intensidad 1.
            if (data.emissive_texture >= 0 && data.emissive.x <= 0.0f && data.emissive.y <= 0.0f &&
                data.emissive.z <= 0.0f) {
                data.emissive = Vec3{1.0f, 1.0f, 1.0f};
            }

            // Con textura, el color difuso de un FBX suele ser un gris 0.8 por
            // defecto que solo oscureceria la imagen: se ignora.
            if (data.albedo_texture < 0) {
                aiColor4D color{1.0f, 1.0f, 1.0f, 1.0f};
                if (material.Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS ||
                    material.Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS) {
                    data.base_color = Vec4{color.r, color.g, color.b, 1.0f};
                }
            }

            // Semitransparente (vidrio, agua): el diferido no lo puede mezclar.
            // Lo recortado por la textura (hojas) no entra aqui: su opacidad
            // de material es 1 y el alfa va en la imagen.
            float opacity = 1.0f;
            if (material.Get(AI_MATKEY_OPACITY, opacity) == AI_SUCCESS && opacity < 0.99f) {
                data.transparent = true;
            }

            out_.materials.push_back(data);
        }

        if (out_.materials.empty()) {
            MaterialData fallback{};
            fallback.name = "Default";
            fallback.base_color = Vec4{0.8f, 0.8f, 0.8f, 1.0f};
            out_.materials.push_back(fallback);
        }
    }

    // Los OBJ no tienen rugosidad: se deduce del exponente de Phong (Ns) con
    // la equivalencia habitual Blinn-Phong -> GGX, alpha = sqrt(2 / (Ns + 2)).
    // Sin brillo especular (Ks ~ 0) el material se considera mate.
    //
    // Minimo 0.3: los exponentes de estos formatos se exageran a menudo (el
    // propio San Miguel lo advierte: "some surfaces are too glossy").
    static float roughnessFromPhong(const aiMaterial& material) {
        float shininess = 0.0f;
        if (material.Get(AI_MATKEY_SHININESS, shininess) != AI_SUCCESS || shininess <= 0.0f) {
            return 0.8f;
        }
        aiColor3D specular{0.04f, 0.04f, 0.04f};
        material.Get(AI_MATKEY_COLOR_SPECULAR, specular);
        if (std::max({specular.r, specular.g, specular.b}) < 0.02f) {
            return 0.9f;
        }
        const float alpha = std::sqrt(2.0f / (shininess + 2.0f));
        return std::clamp(std::sqrt(alpha), 0.3f, 1.0f);
    }

    // En los OBJ el normal map suele ir como "map_Bump", que assimp trata como
    // mapa de alturas. Solo se usa si el archivo es un normal map de verdad:
    // en el San Miguel se distinguen por el prefijo "N_".
    std::int32_t loadNormalFromBump(const aiMaterial& material) {
        aiString path;
        if (material.GetTextureCount(aiTextureType_HEIGHT) == 0 ||
            material.GetTexture(aiTextureType_HEIGHT, 0, &path) != AI_SUCCESS) {
            return -1;
        }
        const std::string file = std::filesystem::path(path.C_Str()).filename().string();
        const bool prefixed = file.size() >= 2 &&
                              std::toupper(static_cast<unsigned char>(file[0])) == 'N' &&
                              file[1] == '_';
        if (!prefixed && !containsNoCase(file, "normal")) {
            return -1;
        }
        return loadTexture(material, {aiTextureType_HEIGHT});
    }

    static bool containsNoCase(const std::string& text, const std::string& word) {
        std::string lower(text);
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return lower.find(word) != std::string::npos;
    }

    // Convenio de los assets de la Open Research Content Archive (ORCA:
    // Bistro, Sun Temple...): el mapa "_Specular" no es un especular clasico
    // sino R = (sin uso), G = rugosidad, B = metalicidad. El mismo reparto de
    // G y B que el metal/rugosidad de glTF.
    std::int32_t loadOrcaSpecular(const aiMaterial& material) {
        aiString path;
        if (material.GetTextureCount(aiTextureType_SPECULAR) == 0 ||
            material.GetTexture(aiTextureType_SPECULAR, 0, &path) != AI_SUCCESS) {
            return -1;
        }
        const std::string file = std::filesystem::path(path.C_Str()).filename().string();
        if (!containsNoCase(file, "_specular")) {
            return -1;
        }
        return loadTexture(material, {aiTextureType_SPECULAR});
    }

    std::int32_t loadTexture(const aiMaterial& material,
                             std::initializer_list<aiTextureType> types) {
        aiString path;
        bool found = false;
        for (const aiTextureType type : types) {
            if (material.GetTextureCount(type) > 0 &&
                material.GetTexture(type, 0, &path) == AI_SUCCESS) {
                found = true;
                break;
            }
        }
        if (!found || path.length == 0) {
            return -1;
        }

        const std::string key = path.C_Str();
        if (const auto it = texture_index_.find(key); it != texture_index_.end()) {
            return it->second;
        }

        TextureData texture{};
        texture.name = std::filesystem::path(key).filename().string();
        bool loaded = false;

        // 1) Incrustada en el archivo ("*0" o por nombre, segun el formato).
        if (const aiTexture* embedded = scene_.GetEmbeddedTexture(path.C_Str())) {
            if (embedded->mHeight == 0) {
                // Comprimida: pcData son mWidth bytes de PNG/JPG.
                const auto* bytes = reinterpret_cast<const std::uint8_t*>(embedded->pcData);
                texture.encoded.assign(bytes, bytes + embedded->mWidth);
                loaded = !texture.encoded.empty();
            } else {
                // Ya descomprimida, en BGRA.
                texture.width = embedded->mWidth;
                texture.height = embedded->mHeight;
                texture.pixels.resize(static_cast<std::size_t>(texture.width) * texture.height * 4);
                for (std::size_t p = 0; p < static_cast<std::size_t>(texture.width) * texture.height;
                     ++p) {
                    const aiTexel& texel = embedded->pcData[p];
                    texture.pixels[p * 4 + 0] = texel.r;
                    texture.pixels[p * 4 + 1] = texel.g;
                    texture.pixels[p * 4 + 2] = texel.b;
                    texture.pixels[p * 4 + 3] = texel.a;
                }
                loaded = true;
            }
        }

        // 2) Archivo externo: la ruta tal cual relativa al modelo, o solo el
        //    nombre junto al modelo (los FBX suelen guardar la ruta absoluta
        //    del ordenador del artista).
        if (!loaded) {
            const std::filesystem::path relative(key);
            for (const std::filesystem::path& candidate :
                 {directory_ / relative, directory_ / relative.filename(),
                  directory_ / "textures" / relative.filename()}) {
                std::error_code error;
                if (vfs::is_regular_file(candidate, error)) {
                    // Se lee despues, en paralelo con las demas (decodeTextures).
                    texture.source_path = candidate.string();
                    loaded = true;
                    break;
                }
            }
        }

        if (!loaded) {
            std::cerr << "[Modelo] No se pudo cargar la textura: " << key << "\n";
            texture_index_.emplace(key, -1);
            return -1;
        }

        const auto index = static_cast<std::int32_t>(out_.textures.size());
        out_.textures.push_back(std::move(texture));
        texture_index_.emplace(key, index);
        return index;
    }

    // --- Animaciones -------------------------------------------------------

    void addAnimations() {
        for (unsigned int a = 0; a < scene_.mNumAnimations; ++a) {
            const aiAnimation& animation = *scene_.mAnimations[a];
            // Los tiempos vienen en "ticks"; sin tasa declarada, 25 es el
            // valor por defecto que usa el propio assimp.
            const double ticks_per_second =
                (animation.mTicksPerSecond > 0.0) ? animation.mTicksPerSecond : 25.0;
            const auto to_seconds = [ticks_per_second](double ticks) {
                return static_cast<float>(ticks / ticks_per_second);
            };

            AnimationClip clip{};
            clip.name = animation.mName.C_Str();
            clip.duration = to_seconds(animation.mDuration);

            for (unsigned int c = 0; c < animation.mNumChannels; ++c) {
                const aiNodeAnim& source = *animation.mChannels[c];

                AnimationChannel channel{};
                channel.node = findNode(source.mNodeName);
                if (channel.node < 0) {
                    continue;
                }

                for (unsigned int k = 0; k < source.mNumPositionKeys; ++k) {
                    channel.positions.push_back(
                        {to_seconds(source.mPositionKeys[k].mTime), toVec3(source.mPositionKeys[k].mValue)});
                }
                for (unsigned int k = 0; k < source.mNumRotationKeys; ++k) {
                    channel.rotations.push_back(
                        {to_seconds(source.mRotationKeys[k].mTime), toQuat(source.mRotationKeys[k].mValue)});
                }
                for (unsigned int k = 0; k < source.mNumScalingKeys; ++k) {
                    channel.scales.push_back(
                        {to_seconds(source.mScalingKeys[k].mTime), toVec3(source.mScalingKeys[k].mValue)});
                }

                clip.channels.push_back(std::move(channel));
            }

            // Pesos de morph (glTF): cada pista nombra el nodo; sus claves
            // dan el peso de cada malla animada (mAnimMeshes) de sus mallas.
            for (unsigned int c = 0; c < animation.mNumMorphMeshChannels && !shape_index_.empty(); ++c) {
                const aiMeshMorphAnim* source = animation.mMorphMeshChannels[c];
                if (source == nullptr || source->mKeys == nullptr) continue;
                std::string node_name = source->mName.C_Str();
                if (const auto star = node_name.find('*'); star != std::string::npos) node_name.resize(star);
                const aiNode* node = scene_.mRootNode->FindNode(node_name.c_str());
                if (node == nullptr) continue;
                std::unordered_map<std::uint32_t, BlendShapeTrack> tracks;
                for (unsigned int k = 0; k < source->mNumKeys; ++k) {
                    const aiMeshMorphKey& key = source->mKeys[k];
                    for (unsigned int v = 0; v < key.mNumValuesAndWeights; ++v) {
                        for (unsigned int m = 0; m < node->mNumMeshes; ++m) {
                            const aiMesh* mesh = scene_.mMeshes[node->mMeshes[m]];
                            const auto it = mesh_shape_.find({mesh, key.mValues[v]});
                            if (it == mesh_shape_.end()) continue;
                            BlendShapeTrack& track = tracks[it->second];
                            track.shape = it->second;
                            const float time = to_seconds(key.mTime);
                            if (track.keys.empty() || track.keys.back().time != time) {
                                track.keys.push_back({time, static_cast<float>(key.mWeights[v])});
                            }
                        }
                    }
                }
                for (auto& [shape, track] : tracks) clip.blend_tracks.push_back(std::move(track));
            }

            out_.animations.push_back(std::move(clip));
        }
    }

    const aiScene& scene_;
    std::filesystem::path directory_;
    ModelData& out_;

    std::unordered_map<std::string, std::int32_t> node_index_;
    std::unordered_map<const aiNode*, std::int32_t> node_pointer_index_;
    std::unordered_multimap<std::string, std::uint32_t> bone_index_;  // nombre -> entradas (una por offset distinto)
    std::unordered_map<std::int32_t, std::uint32_t> node_bone_index_;
    std::unordered_map<std::string, std::int32_t> texture_index_;
    std::unordered_set<unsigned int> skinned_meshes_done_;
    bool static_scene_ = false;
    bool fbx_ = false;
    // Formas de mezcla: por nombre, y (malla, indice de mAnimMeshes) -> forma.
    struct MeshShapeHash {
        std::size_t operator()(const std::pair<const aiMesh*, unsigned int>& k) const {
            return std::hash<const void*>()(k.first) ^ (static_cast<std::size_t>(k.second) * 0x9E3779B97F4A7C15ull);
        }
    };
    std::unordered_map<std::string, std::uint32_t> shape_index_;
    std::unordered_map<std::pair<const aiMesh*, unsigned int>, std::uint32_t, MeshShapeHash> mesh_shape_;
};

// Parte las submallas de un modelo estatico en clusteres (por el centro de
// cada triangulo) para que el frustum culling pueda descartar trozos de un
// escenario.
//
// Independiente de la escala: antes las celdas median 5 unidades fijas y un
// FBX en centimetros (vertices en cm, la escala 0.01 va en el nodo) acababa
// en celdas de 5 cm: miles de submallas, y por tanto miles de llamadas de
// dibujo y cambios de material, en un solo objeto. Ahora:
//   - las submallas del mismo material y nodo se juntan primero;
//   - la rejilla es relativa a la caja del grupo (kCellsPerAxis por lado);
//   - un cluster no se cierra hasta tener kMinClusterTriangles, recorriendo
//     las celdas en orden de Morton para que los que se juntan sean vecinos.
// Asi el numero de clusteres queda acotado por triangulos / minimo, sea cual
// sea la unidad del archivo.
constexpr std::uint32_t kCellsPerAxis = 32;
constexpr std::uint32_t kMinClusterTriangles = 1024;

std::uint64_t spreadBits(std::uint64_t v) {
    // 21 bits -> cada bit separado por dos ceros (Morton 3D).
    v &= 0x1FFFFF;
    v = (v | (v << 32)) & 0x1F00000000FFFFull;
    v = (v | (v << 16)) & 0x1F0000FF0000FFull;
    v = (v | (v << 8)) & 0x100F00F00F00F00Full;
    v = (v | (v << 4)) & 0x10C30C30C30C30C3ull;
    v = (v | (v << 2)) & 0x1249249249249249ull;
    return v;
}

void clusterRanges(const std::vector<SkinnedVertex>& vertices, std::vector<std::uint32_t>& source_indices,
                   std::vector<SubMesh>& submeshes) {
    // Grupos (material, nodo) en el orden en que aparecen.
    struct Group {
        std::uint32_t material;
        std::int32_t node;
        std::vector<std::size_t> submeshes;
    };
    std::vector<Group> groups;
    {
        std::unordered_map<std::uint64_t, std::size_t> group_of;
        for (std::size_t s = 0; s < submeshes.size(); ++s) {
            const SubMesh& submesh = submeshes[s];
            const std::uint64_t key = (static_cast<std::uint64_t>(submesh.material) << 32) |
                                      static_cast<std::uint32_t>(submesh.node);
            const auto [it, inserted] = group_of.try_emplace(key, groups.size());
            if (inserted) {
                groups.push_back(Group{submesh.material, submesh.node, {}});
            }
            groups[it->second].submeshes.push_back(s);
        }
    }

    std::vector<SubMesh> clustered;
    std::vector<std::uint32_t> indices;
    indices.reserve(source_indices.size());

    struct Triangle {
        std::uint64_t cell;
        std::uint32_t first;
        Vec3 center;
    };
    std::vector<Triangle> triangles;

    for (const Group& group : groups) {
        triangles.clear();
        Vec3 low{1e30f, 1e30f, 1e30f};
        Vec3 high{-1e30f, -1e30f, -1e30f};
        for (const std::size_t s : group.submeshes) {
            const SubMesh& submesh = submeshes[s];
            for (std::uint32_t i = 0; i + 2 < submesh.index_count; i += 3) {
                const std::uint32_t first = submesh.first_index + i;
                const Vec3 center = (vertices[source_indices[first]].position +
                                     vertices[source_indices[first + 1]].position +
                                     vertices[source_indices[first + 2]].position) *
                                    (1.0f / 3.0f);
                low = Vec3{std::min(low.x, center.x), std::min(low.y, center.y),
                           std::min(low.z, center.z)};
                high = Vec3{std::max(high.x, center.x), std::max(high.y, center.y),
                            std::max(high.z, center.z)};
                triangles.push_back(Triangle{0, first, center});
            }
        }
        if (triangles.empty()) {
            continue;
        }

        // Pocos triangulos: no merece la pena partir (una sola llamada).
        const bool split = triangles.size() >= 2 * kMinClusterTriangles;
        if (split) {
            const float extent =
                std::max({high.x - low.x, high.y - low.y, high.z - low.z, 1e-6f});
            const float cell_size = extent / static_cast<float>(kCellsPerAxis);
            const auto cell_of = [&](float value, float origin) {
                const auto c = static_cast<std::int64_t>((value - origin) / cell_size);
                return static_cast<std::uint64_t>(
                    std::clamp<std::int64_t>(c, 0, kCellsPerAxis - 1));
            };
            for (Triangle& t : triangles) {
                t.cell = (spreadBits(cell_of(t.center.x, low.x)) << 2) |
                         (spreadBits(cell_of(t.center.y, low.y)) << 1) |
                         spreadBits(cell_of(t.center.z, low.z));
            }
            std::stable_sort(triangles.begin(), triangles.end(),
                             [](const Triangle& a, const Triangle& b) { return a.cell < b.cell; });
        }

        std::uint32_t in_cluster = 0;
        for (std::size_t t = 0; t < triangles.size(); ++t) {
            const bool new_cell = t == 0 || triangles[t].cell != triangles[t - 1].cell;
            if (t == 0 || (split && new_cell && in_cluster >= kMinClusterTriangles)) {
                SubMesh cluster{};
                cluster.first_index = static_cast<std::uint32_t>(indices.size());
                cluster.material = group.material;
                cluster.node = group.node;
                clustered.push_back(cluster);
                in_cluster = 0;
            }
            for (std::uint32_t k = 0; k < 3; ++k) {
                indices.push_back(source_indices[triangles[t].first + k]);
            }
            clustered.back().index_count += 3;
            ++in_cluster;
        }
        // El ultimo cluster se queda con pocos triangulos: al anterior.
        if (split && clustered.size() >= 2 && in_cluster < kMinClusterTriangles / 2) {
            SubMesh& previous = clustered[clustered.size() - 2];
            if (previous.material == group.material && previous.node == group.node &&
                previous.first_index + previous.index_count == clustered.back().first_index) {
                previous.index_count += clustered.back().index_count;
                clustered.pop_back();
            }
        }
    }

    // Las submallas de un mismo material, seguidas: el renderizador solo
    // cambia de material al pasar de un grupo a otro.
    std::stable_sort(clustered.begin(), clustered.end(),
                     [](const SubMesh& a, const SubMesh& b) { return a.material < b.material; });

    source_indices = std::move(indices);
    submeshes = std::move(clustered);
}

void clusterSubmeshesImpl(ModelData& model) {
    clusterRanges(model.vertices, model.indices, model.submeshes);
}

// Convierte un mapa de alturas (RGBA8, se usa la luminancia) en un normal map
// en espacio tangente con la convencion de OpenGL (+Y hacia arriba en la
// imagen), la misma de los normal maps de glTF que espera skinned.frag.
// Pendiente con diferencias centrales; los bordes envuelven porque estas
// texturas se repiten en mosaico.
void heightToNormalMap(TextureData& texture) {
    // Cuanto relieve da una variacion completa de altura entre texeles
    // vecinos. Mas alto = relieve mas marcado.
    constexpr float kStrength = 3.0f;

    const std::uint32_t w = texture.width;
    const std::uint32_t h = texture.height;
    std::vector<float> height(static_cast<std::size_t>(w) * h);
    for (std::size_t i = 0; i < height.size(); ++i) {
        const std::uint8_t* p = &texture.pixels[i * 4];
        height[i] = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) / 255.0f;
    }

    const auto at = [&](std::int64_t x, std::int64_t y) {
        x = (x % w + w) % w;
        y = (y % h + h) % h;
        return height[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)];
    };

    for (std::int64_t y = 0; y < h; ++y) {
        for (std::int64_t x = 0; x < w; ++x) {
            const float dx = (at(x + 1, y) - at(x - 1, y)) * 0.5f;
            const float dy_down = (at(x, y + 1) - at(x, y - 1)) * 0.5f;
            // La normal se inclina en contra de la pendiente. Las filas crecen
            // hacia abajo, asi que "arriba en la imagen" es -dy_down.
            float nx = -dx * kStrength;
            float ny = dy_down * kStrength;
            float nz = 1.0f;
            const float inverse = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz);
            nx *= inverse;
            ny *= inverse;
            nz *= inverse;

            std::uint8_t* out = &texture.pixels[(static_cast<std::size_t>(y) * w + x) * 4];
            out[0] = static_cast<std::uint8_t>(std::lround((nx * 0.5f + 0.5f) * 255.0f));
            out[1] = static_cast<std::uint8_t>(std::lround((ny * 0.5f + 0.5f) * 255.0f));
            out[2] = static_cast<std::uint8_t>(std::lround((nz * 0.5f + 0.5f) * 255.0f));
            out[3] = 255;
        }
    }
}

// Decodifica todas las texturas comprimidas usando todos los nucleos: un
// escenario trae cientos de PNG grandes y, uno detras de otro, tardarian
// casi un minuto.
std::atomic<std::uint32_t> g_max_texture_size{0};
std::atomic<bool> g_decode_block_compressed{false};

// Reduce una textura hasta que su lado mayor no pase de `max_size`: RGBA8 a
// la mitad con media de 2x2 (varias veces si hace falta); las comprimidas con
// mips, quitando los niveles mas grandes. Devuelve si cambio.
bool limitTextureSize(TextureData& texture, std::uint32_t max_size) {
    if (max_size == 0 || std::max(texture.width, texture.height) <= max_size) return false;
    if (texture.format != TextureFormat::Rgba8) {
        std::size_t offset = 0;
        while (texture.mip_levels > 1 && std::max(texture.width, texture.height) > max_size) {
            offset += mipByteSize(texture.format, texture.width, texture.height);
            texture.width = std::max(texture.width / 2, 1u);
            texture.height = std::max(texture.height / 2, 1u);
            --texture.mip_levels;
        }
        if (offset == 0 || offset >= texture.pixels.size()) return false;
        texture.pixels.erase(texture.pixels.begin(), texture.pixels.begin() + static_cast<std::ptrdiff_t>(offset));
        texture.pixels.shrink_to_fit();
        return true;
    }
    while (std::max(texture.width, texture.height) > max_size && texture.width > 1 && texture.height > 1) {
        const std::uint32_t w = texture.width / 2;
        const std::uint32_t h = texture.height / 2;
        std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h * 4);
        for (std::uint32_t y = 0; y < h; ++y) {
            const std::uint8_t* row0 = texture.pixels.data() + static_cast<std::size_t>(y) * 2 * texture.width * 4;
            const std::uint8_t* row1 = row0 + static_cast<std::size_t>(texture.width) * 4;
            std::uint8_t* dst = out.data() + static_cast<std::size_t>(y) * w * 4;
            for (std::uint32_t x = 0; x < w; ++x) {
                for (int c = 0; c < 4; ++c) {
                    const unsigned sum = row0[x * 8 + c] + row0[x * 8 + 4 + c] + row1[x * 8 + c] + row1[x * 8 + 4 + c];
                    dst[x * 4 + c] = static_cast<std::uint8_t>((sum + 2) / 4);
                }
            }
        }
        texture.pixels = std::move(out);
        texture.width = w;
        texture.height = h;
    }
    return true;
}

// La ruta de `source_path`: en UTF-8 (la de las variantes de material) o, si
// asi no existe, tal cual (la de los importadores).
std::filesystem::path sourceFilePath(const std::string& source) {
    std::filesystem::path path(std::u8string(source.begin(), source.end()));
    std::error_code ec;
    if (!vfs::exists(path, ec)) path = std::filesystem::path(source);
    return path;
}

// Decodifica una textura en su sitio (lee su archivo si solo tenia ruta).
// Con la compresion activa (TextureCompression.h), las imagenes salen en BC7
// con sus mips: de la cache si ya se comprimieron, si no se comprimen aqui
// (una vez) y se guardan. Devuelve false si no se pudo (queda un texel
// blanco).
bool decodeTexture(TextureData& texture, std::mutex& log_mutex, TextureTail* tail = nullptr) {
    bool ok = true;
    // Movil con texturas exportadas en ASTC/ETC2 (MobileTextures.h): si esta
    // la suya, tal cual (sin decodificar nada en la CPU).
    if (mobileTextureCacheActive()) {
        TextureData mobile;
        if (loadMobileTexture(texture, mobile)) {
            mobile.name = texture.name;
            texture = std::move(mobile);
            limitTextureSize(texture, g_max_texture_size.load());
            return true;
        }
    }
    // Con su archivo: la clave de la cache sale de su ruta, tamano y fecha,
    // y si ya esta comprimida ni se lee la imagen.
    std::uint64_t file_key = 0;
    if (texture.encoded.empty() && texture.pixels.empty() && !texture.source_path.empty() &&
        textureCompressionEnabled() && !g_decode_block_compressed.load()) {
        file_key = lazyTextureKey(texture);
        if (file_key != 0 && loadCachedTexture(file_key, texture, tail)) {
            limitTextureSize(texture, g_max_texture_size.load());
            return true;
        }
    }
    if (texture.encoded.empty() && !texture.source_path.empty()) {
        readFile(sourceFilePath(texture.source_path), texture.encoded);
    }
    if (texture.encoded.empty()) {
        if (texture.pixels.empty()) {
            // Archivo que ya no existe: texel blanco.
            texture.width = 1;
            texture.height = 1;
            texture.pixels = {255, 255, 255, 255};
            ok = false;
        }
        return ok;  // Ya venia descomprimida.
    }
    const bool dds = isDds(texture.encoded.data(), texture.encoded.size());
    // Las GPU sin BC (movil) no la leerian: alli se queda en RGBA8.
    const bool compress = !dds && textureCompressionEnabled() && !g_decode_block_compressed.load();
    std::uint64_t key = 0;
    bool cached = false;
    bool owner = false;  // esta llamada comprime (endTextureCompression al final)
    if (compress) {
        key = file_key != 0 ? file_key
                            : textureCacheKey(texture.encoded.data(), texture.encoded.size(), texture.height_map,
                                              texture.usage);
        cached = file_key == 0 && loadCachedTexture(key, texture);
        // Otro hilo la esta comprimiendo: se espera y se lee de la cache. En
        // el juego (cache de solo lectura) lo que no esta no se comprime.
        if (!cached && textureCacheWritable()) {
            owner = beginTextureCompression(key);
            if (!owner) cached = loadCachedTexture(key, texture);
        }
    }
    if (!cached) {
        const bool decoded = dds ? parseDds(texture.encoded.data(), texture.encoded.size(), texture)
                                 : decodeImage(texture.encoded.data(), texture.encoded.size(), texture);
        if (!decoded) {
            // Imagen danada: un texel blanco para que el material siga
            // siendo valido.
            texture.width = 1;
            texture.height = 1;
            texture.pixels = {255, 255, 255, 255};
            ok = false;
        } else {
            if (texture.height_map && texture.format == TextureFormat::Rgba8) heightToNormalMap(texture);
            // A BC1/BC7 con sus mips, a tamano completo (la cache vale para
            // cualquier calidad de texturas: abajo se quitan los mips que
            // sobren).
            if (owner && std::max(texture.width, texture.height) >= 64) {
                const auto start = std::chrono::steady_clock::now();
                const std::uint32_t w = texture.width, h = texture.height;
                if (compressTexture(texture, key)) {
                    const std::lock_guard<std::mutex> lock(log_mutex);
                    std::cout << "[Texturas] " << texture.name << " comprimida a "
                              << (texture.format == TextureFormat::Bc1 ? "BC1" : "BC7") << " (" << w << "x" << h
                              << ") en " << std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count()
                              << " s\n";
                }
            }
        }
    }
    if (owner) endTextureCompression(key);
    // Calidad de texturas (perfil de hardware): una de 16K sin
    // comprimir son 1.3 GB de VRAM con sus mips.
    const std::uint32_t before = std::max(texture.width, texture.height);
    if (limitTextureSize(texture, g_max_texture_size.load())) {
        const std::lock_guard<std::mutex> lock(log_mutex);
        std::cout << "[Modelo] Textura " << texture.name << " reducida de " << before << " a "
                  << std::max(texture.width, texture.height) << " (calidad de texturas)\n";
    }
    // GPU sin texturas BC: el nivel 0 (ya reducido) a RGBA8; los mips
    // los genera la GPU al subirla.
    if (texture.format != TextureFormat::Rgba8 && g_decode_block_compressed.load()) {
        std::vector<std::uint8_t> rgba = decodeBlockCompressed(texture);
        if (!rgba.empty()) {
            texture.pixels = std::move(rgba);
            texture.format = TextureFormat::Rgba8;
            texture.mip_levels = 1;
        }
    }
    texture.encoded.clear();
    texture.encoded.shrink_to_fit();
    return ok;
}

void decodeTextures(ModelData& model) {
    std::atomic<std::size_t> next{0};
    std::atomic<std::uint32_t> failed{0};
    std::mutex log_mutex;

    const auto worker = [&]() {
        for (std::size_t i = next++; i < model.textures.size(); i = next++) {
            if (!decodeTexture(model.textures[i], log_mutex)) ++failed;
        }
    };

    // (No mas hilos que texturas: una variante de material con dos texturas
    // lanzaba 16.)
    const auto thread_count = static_cast<unsigned int>(std::clamp<std::size_t>(
        std::min<std::size_t>(std::thread::hardware_concurrency(), model.textures.size()), 1, 16));
    std::vector<std::thread> threads;
    threads.reserve(thread_count);
    for (unsigned int t = 0; t < thread_count; ++t) {
        threads.emplace_back(worker);
    }
    for (std::thread& thread : threads) {
        thread.join();
    }

    if (failed > 0) {
        std::cerr << "[Modelo] " << failed << " texturas no se pudieron decodificar\n";
    }
}

// Cronometro de las fases de una importacion (se escriben en el log).
class StageTimer {
public:
    void lap(const char* stage) {
        const auto now = std::chrono::steady_clock::now();
        std::cout << "[Modelo]   " << stage << ": "
                  << std::chrono::duration<float>(now - last_).count() << " s\n";
        last_ = now;
    }

private:
    std::chrono::steady_clock::time_point last_ = std::chrono::steady_clock::now();
};

// true si el nodo o alguno de sus descendientes lleva mallas.
bool subtreeHasMeshes(const aiNode* node) {
    if (node->mNumMeshes > 0) {
        return true;
    }
    for (unsigned int i = 0; i < node->mNumChildren; ++i) {
        if (subtreeHasMeshes(node->mChildren[i])) {
            return true;
        }
    }
    return false;
}

// Repara las tomas de una escena leida SIN ValidateDataStructure (un FBX con
// una toma rota se rechazaba entero): fuera las pistas nulas, vacias o con
// valores no finitos, las subpistas con contador pero sin claves y las tomas
// que se quedan sin pistas; si las claves pasan de la duracion, la duracion
// se alarga. Devuelve una linea por arreglo (para el aviso). Lo demas (mallas,
// nodos) lo vuelve a mirar ValidateDataStructure despues.
std::vector<std::string> repairAnimations(aiScene& scene) {
    std::vector<std::string> notes;
    const auto finite3 = [](const aiVector3D& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    const auto finiteQ = [](const aiQuaternion& q) {
        return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
    };
    unsigned int kept_animations = 0;
    for (unsigned int a = 0; a < scene.mNumAnimations; ++a) {
        aiAnimation* animation = scene.mAnimations != nullptr ? scene.mAnimations[a] : nullptr;
        if (animation == nullptr) {
            notes.push_back("toma " + std::to_string(a) + " nula");
            continue;
        }
        const std::string take = std::string("\"") + animation->mName.C_Str() + "\"";
        double last_key = 0.0;
        unsigned int kept = 0;
        unsigned int dropped = 0;
        for (unsigned int c = 0; c < animation->mNumChannels && animation->mChannels != nullptr; ++c) {
            aiNodeAnim* channel = animation->mChannels[c];
            bool valid = channel != nullptr;
            if (valid) {
                // Subpistas con contador y sin claves: se vacian (assimp libera
                // el puntero igual al destruir la pista).
                if (channel->mPositionKeys == nullptr) channel->mNumPositionKeys = 0;
                if (channel->mRotationKeys == nullptr) channel->mNumRotationKeys = 0;
                if (channel->mScalingKeys == nullptr) channel->mNumScalingKeys = 0;
                valid = channel->mNumPositionKeys + channel->mNumRotationKeys + channel->mNumScalingKeys > 0;
                for (unsigned int k = 0; valid && k < channel->mNumPositionKeys; ++k) {
                    const aiVectorKey& key = channel->mPositionKeys[k];
                    valid = std::isfinite(key.mTime) && finite3(key.mValue);
                    last_key = valid ? std::max(last_key, key.mTime) : last_key;
                }
                for (unsigned int k = 0; valid && k < channel->mNumRotationKeys; ++k) {
                    const aiQuatKey& key = channel->mRotationKeys[k];
                    valid = std::isfinite(key.mTime) && finiteQ(key.mValue);
                    last_key = valid ? std::max(last_key, key.mTime) : last_key;
                }
                for (unsigned int k = 0; valid && k < channel->mNumScalingKeys; ++k) {
                    const aiVectorKey& key = channel->mScalingKeys[k];
                    valid = std::isfinite(key.mTime) && finite3(key.mValue);
                    last_key = valid ? std::max(last_key, key.mTime) : last_key;
                }
            }
            if (!valid) {
                delete channel;
                ++dropped;
                continue;
            }
            animation->mChannels[kept++] = channel;
        }
        if (animation->mChannels == nullptr) animation->mNumChannels = 0;
        else animation->mNumChannels = kept;
        // Pistas de morph sin claves: fuera.
        unsigned int kept_morph = 0;
        for (unsigned int c = 0; c < animation->mNumMorphMeshChannels && animation->mMorphMeshChannels != nullptr; ++c) {
            aiMeshMorphAnim* morph = animation->mMorphMeshChannels[c];
            if (morph == nullptr || (morph->mNumKeys > 0 && morph->mKeys == nullptr)) {
                delete morph;
                ++dropped;
                continue;
            }
            animation->mMorphMeshChannels[kept_morph++] = morph;
        }
        if (animation->mMorphMeshChannels == nullptr) animation->mNumMorphMeshChannels = 0;
        else animation->mNumMorphMeshChannels = kept_morph;
        if (dropped > 0) notes.push_back("toma " + take + ": " + std::to_string(dropped) + " pistas invalidas quitadas");
        if (animation->mNumChannels == 0 && animation->mNumMorphMeshChannels == 0) {
            notes.push_back("toma " + take + " sin pistas validas: descartada");
            delete animation;
            continue;
        }
        if (animation->mDuration > 0.0 && last_key > animation->mDuration + 0.001) {
            notes.push_back("toma " + take + ": claves hasta " + std::to_string(last_key) + " con duracion " +
                            std::to_string(animation->mDuration) + " (se alarga)");
            animation->mDuration = last_key;
        }
        scene.mAnimations[kept_animations++] = animation;
    }
    scene.mNumAnimations = kept_animations;
    if (kept_animations == 0 && scene.mAnimations != nullptr) {
        // Sin tomas el array debe ser nulo (ValidateDataStructure lo exige).
        delete[] scene.mAnimations;
        scene.mAnimations = nullptr;
    }
    return notes;
}

// Los pasos que unen vertices y lo que va detras.
constexpr unsigned int kJoinSteps =
    aiProcess_JoinIdenticalVertices | aiProcess_LimitBoneWeights | aiProcess_ImproveCacheLocality;

// Une los vertices iguales mirando tambien sus huesos. assimp une los que tienen
// igual el sitio, la normal y las UV y se queda con los pesos del primero: dos
// partes que se tocan y luego se separan (un molde que se abre, una boca
// cerrada) salian cosidas por triangulos estirados. Los pesos van a esa
// comparacion en un canal de UV de mas, que se quita al acabar.
const aiScene* joinVertices(Assimp::Importer& importer, const aiScene* scene, unsigned int steps) {
    if (steps == 0) return scene;
    std::vector<std::pair<aiMesh*, unsigned int>> marked;
    for (unsigned int m = 0; m < scene->mNumMeshes; ++m) {
        aiMesh& mesh = *scene->mMeshes[m];
        const unsigned int channel = mesh.GetNumUVChannels();
        if (mesh.mNumBones < 2 || channel >= AI_MAX_NUMBER_OF_TEXTURECOORDS) continue;
        auto* marks = new aiVector3D[mesh.mNumVertices];
        for (unsigned int b = 0; b < mesh.mNumBones; ++b) {
            const aiBone& bone = *mesh.mBones[b];
            const float n = static_cast<float>(b + 1);
            const aiVector3D key(n / static_cast<float>(mesh.mNumBones), std::fmod(n * 0.6180340f, 1.0f),
                                 std::fmod(n * 0.7548777f, 1.0f));
            for (unsigned int w = 0; w < bone.mNumWeights; ++w) {
                if (bone.mWeights[w].mVertexId < mesh.mNumVertices) {
                    marks[bone.mWeights[w].mVertexId] += key * bone.mWeights[w].mWeight;
                }
            }
        }
        mesh.mTextureCoords[channel] = marks;
        mesh.mNumUVComponents[channel] = 3;
        marked.emplace_back(&mesh, channel);
    }
    const aiScene* joined = importer.ApplyPostProcessing(steps);
    if (joined == nullptr) return nullptr;
    for (const auto& [mesh, channel] : marked) {
        delete[] mesh->mTextureCoords[channel];
        mesh->mTextureCoords[channel] = nullptr;
        mesh->mNumUVComponents[channel] = 0;
    }
    return joined;
}

// Lee `path` con `flags`. Si ValidateDataStructure rechaza la escena (casi
// siempre por una toma rota), la vuelve a leer sin post-proceso, repara las
// tomas, avisa y aplica los mismos pasos (validacion incluida: si lo roto es
// la malla, sigue fallando como antes).
const aiScene* readSceneRepairingTakes(Assimp::Importer& importer, const std::filesystem::path& path,
                                       unsigned int flags) {
    readThroughVfs(importer, path);
    const unsigned int join = flags & kJoinSteps;
    flags &= ~kJoinSteps;
    const aiScene* scene = importer.ReadFile(utf8(path), flags);
    if (scene != nullptr) return joinVertices(importer, scene, join);
    if ((flags & aiProcess_ValidateDataStructure) == 0) return scene;
    const std::string first_error = importer.GetErrorString();
    const aiScene* raw = importer.ReadFile(utf8(path), 0);
    if (raw == nullptr) {
        // No es la validacion: se devuelve el error de la primera lectura.
        throw std::runtime_error("No se pudo cargar el modelo " + utf8(path) + ": " + first_error);
    }
    // La escena es del Importer y nadie mas la ve todavia: se puede retocar.
    const std::vector<std::string> notes = repairAnimations(*const_cast<aiScene*>(raw));
    std::cerr << "[Modelo] Aviso: " << path.filename().string() << " no paso la validacion de assimp (" << first_error
              << "); se reintenta quitando lo invalido de las tomas.\n";
    for (const std::string& note : notes) std::cerr << "[Modelo]   " << note << "\n";
    scene = importer.ApplyPostProcessing(flags);
    if (scene == nullptr) {
        throw std::runtime_error("No se pudo cargar el modelo " + utf8(path) + ": " + first_error +
                                 (notes.empty() ? std::string() : " (y tras reparar las tomas: " +
                                                                      std::string(importer.GetErrorString()) + ")"));
    }
    return joinVertices(importer, scene, join);
}

// `keep_hierarchy`: para el importador de assets. Sin hornear los nodos ni
// agrupar en clusteres (se hace despues, por pieza) y sin animaciones.
// Pasa el avance de assimp (lectura 0..0.5, post-proceso 0.5..1) al editor.
class ProgressForwarder : public Assimp::ProgressHandler {
public:
    explicit ProgressForwarder(ImportProgressCallback callback) : callback_(std::move(callback)) {}
    bool Update(float percentage) override {
        if (percentage >= 0.0f) callback_(std::min(percentage, 1.0f));
        return true;  // nunca se cancela
    }

private:
    ImportProgressCallback callback_;
};

// Metros por unidad del archivo (FBX: UnitScaleFactor en centimetros).
float sceneUnitScale(const aiScene& scene) {
    if (scene.mMetaData == nullptr) return 1.0f;
    double d = 0.0;
    float f = 0.0f;
    std::int32_t i = 0;
    double factor = 0.0;
    if (scene.mMetaData->Get("UnitScaleFactor", d)) factor = d;
    else if (scene.mMetaData->Get("UnitScaleFactor", f)) factor = f;
    else if (scene.mMetaData->Get("UnitScaleFactor", i)) factor = i;
    return factor > 1e-6 && factor < 1e6 ? static_cast<float>(factor * 0.01) : 1.0f;
}

ModelData importWithAssimp(const std::filesystem::path& path, bool force_static,
                           bool keep_hierarchy = false,
                           const ImportProgressCallback& on_progress = {}) {
    Assimp::Importer importer;
    if (on_progress) {
        // El Importer se queda con el handler y lo borra.
        importer.SetProgressHandler(new ProgressForwarder(on_progress));
    }

    // Sin los nodos auxiliares "$AssimpFbx$" de los pivotes: las pistas de
    // animacion apuntan directamente a los huesos.
    importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_PRESERVE_PIVOTS, false);
    importer.SetPropertyInteger(AI_CONFIG_PP_LBW_MAX_WEIGHTS,
                                static_cast<int>(kMaxBoneInfluences));
    importer.SetPropertyInteger(AI_CONFIG_PP_SBP_REMOVE,
                                aiPrimitiveType_POINT | aiPrimitiveType_LINE);

    // FlipUVs: assimp da el origen de las UV abajo (convencion de OpenGL) y
    // las imagenes se suben empezando por la fila de arriba.
    // CalcTangentSpace: tangentes para los normal maps (glTF no siempre las
    // trae).
    const unsigned int flags = aiProcess_Triangulate | aiProcess_GenSmoothNormals |
                               aiProcess_CalcTangentSpace |
                               aiProcess_JoinIdenticalVertices | aiProcess_LimitBoneWeights |
                               aiProcess_FlipUVs | aiProcess_SortByPType |
                               aiProcess_ImproveCacheLocality | aiProcess_ValidateDataStructure;

    StageTimer timer;
    const aiScene* scene = readSceneRepairingTakes(importer, path, flags);
    timer.lap("lectura y procesado de assimp");
    // Paquetes de animaciones sin malla (solo esqueleto: Motifect, Mixamo
    // "without skin"): assimp los marca incompletos, pero sirven como clips.
    if (scene == nullptr || scene->mRootNode == nullptr ||
        ((scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) != 0 && scene->mNumAnimations == 0)) {
        throw std::runtime_error("No se pudo cargar el modelo " + utf8(path) + ": " +
                                 importer.GetErrorString());
    }

    // Escenario estatico (Bistro: miles de objetos, cada uno en su nodo): las
    // transformaciones de los nodos se hornean en los vertices. Queda un solo
    // hueso identidad y las cajas de las submallas valen tal cual para el
    // frustum culling. Lo es si ninguna malla tiene huesos y ninguna animacion
    // mueve un nodo con mallas (el FBX de Bistro trae una animacion, pero de
    // camaras y luces: se descarta).
    bool skinned = false;
    if (keep_hierarchy) {
        ModelData model{};
        model.name = path.filename().string();
        Converter(*scene, path.parent_path(), model, /*static_scene=*/true).run();
        timer.lap("conversion al formato del motor (con jerarquia)");
        computeSubmeshBounds(model);
        return model;
    }
    // Solo esqueleto y animaciones (sin malla): se conserva la jerarquia.
    skinned = scene->mNumMeshes == 0 && scene->mNumAnimations > 0 && !force_static;
    for (unsigned int m = 0; m < scene->mNumMeshes && !skinned && !force_static; ++m) {
        skinned = scene->mMeshes[m]->HasBones();
    }
    for (unsigned int a = 0; a < scene->mNumAnimations && !skinned && !force_static; ++a) {
        const aiAnimation& animation = *scene->mAnimations[a];
        for (unsigned int c = 0; c < animation.mNumChannels && !skinned; ++c) {
            const aiNode* node = scene->mRootNode->FindNode(animation.mChannels[c]->mNodeName);
            skinned = node != nullptr && subtreeHasMeshes(node);
        }
    }
    // Mallas con formas de mezcla sin esqueleto (asset.import.BlendShapeMeshes):
    // pieza animada (sin hornear) para que conserven sus formas y pistas.
    if (!force_static && importBlendShapes() && importBlendShapeMeshes()) {
        for (unsigned int m = 0; m < scene->mNumMeshes && !skinned; ++m) {
            skinned = scene->mMeshes[m]->mNumAnimMeshes > 0;
        }
    }
    if (!skinned) {
        scene = importer.ApplyPostProcessing(aiProcess_PreTransformVertices);
        timer.lap("horneado de nodos");
        if (scene == nullptr) {
            throw std::runtime_error("Fallo al hornear los nodos de " + utf8(path) + ": " +
                                     importer.GetErrorString());
        }
    }

    ModelData model{};
    model.name = path.filename().string();
    Converter(*scene, path.parent_path(), model, /*static_scene=*/!skinned, isFbx(path)).run();
    timer.lap("conversion al formato del motor");
    if (!skinned) {
        clusterSubmeshesImpl(model);
        timer.lap("clusteres");
    }
    computeSubmeshBounds(model);
    return model;
}

}  // namespace

void computeSubmeshBounds(ModelData& model) {
    for (SubMesh& submesh : model.submeshes) {
        Vec3 low{1e30f, 1e30f, 1e30f};
        Vec3 high{-1e30f, -1e30f, -1e30f};
        for (std::uint32_t i = 0; i < submesh.index_count; ++i) {
            const Vec3& p = model.vertices[model.indices[submesh.first_index + i]].position;
            low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        submesh.bounds_min = low;
        submesh.bounds_max = high;
    }
}

ModelData importModelSource(const std::filesystem::path& path, bool force_static,
                            const ImportProgressCallback& on_progress) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // Los OBJ (escenarios enormes) van por el lector propio en paralelo; el
    // resto de formatos, por assimp.
    if (extension == ".obj") return loadObj(path);
    if (useUfbx(path)) return detail::importFbxWithUfbx(path, force_static, false, on_progress);
    return importWithAssimp(path, force_static, false, on_progress);
}

ModelData importModelHierarchy(const std::filesystem::path& path,
                               const ImportProgressCallback& on_progress) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension == ".obj") return loadObj(path, /*by_object=*/true);
    if (useUfbx(path)) return detail::importFbxWithUfbx(path, false, /*keep_hierarchy=*/true, on_progress);
    return importWithAssimp(path, false, /*keep_hierarchy=*/true, on_progress);
}

void clusterSubmeshes(ModelData& model) {
    clusterSubmeshesImpl(model);
    computeSubmeshBounds(model);
}

void clusterIndexRanges(const std::vector<SkinnedVertex>& vertices, std::vector<std::uint32_t>& indices,
                        std::vector<SubMesh>& submeshes) {
    clusterRanges(vertices, indices, submeshes);
    for (SubMesh& submesh : submeshes) {
        Vec3 low{1e30f, 1e30f, 1e30f};
        Vec3 high{-1e30f, -1e30f, -1e30f};
        for (std::uint32_t i = 0; i < submesh.index_count; ++i) {
            const Vec3& p = vertices[indices[submesh.first_index + i]].position;
            low = Vec3{std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = Vec3{std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        submesh.bounds_min = low;
        submesh.bounds_max = high;
    }
}

bool isOverClustered(const ModelData& model) {
    // Solo modelos estaticos (un hueso, sin animaciones): los animados no se
    // agrupan en clusteres.
    if (model.bones.size() > 1 || !model.animations.empty() || model.submeshes.size() <= 64) {
        return false;
    }
    const std::size_t triangles = model.indices.size() / 3;
    // Tope que da clusterSubmeshes(): uno por cada kMinClusterTriangles mas
    // uno por grupo (material, nodo).
    std::unordered_set<std::uint64_t> groups;
    for (const SubMesh& submesh : model.submeshes) {
        groups.insert((static_cast<std::uint64_t>(submesh.material) << 32) |
                      static_cast<std::uint32_t>(submesh.node));
    }
    const std::size_t expected = triangles / kMinClusterTriangles + groups.size();
    return model.submeshes.size() > 2 * expected;
}

std::uint32_t embedTextures(ModelData& model) {
    std::uint32_t missing = 0;
    for (TextureData& texture : model.textures) {
        if (texture.encoded.empty() && !texture.source_path.empty()) {
            if (!readFile(std::filesystem::path(texture.source_path), texture.encoded)) {
                ++missing;
            }
        }
        texture.source_path.clear();
    }
    return missing;
}

void setMaxTextureSize(std::uint32_t size) { g_max_texture_size.store(size); }
void setDecodeBlockCompressed(bool decode) { g_decode_block_compressed.store(decode); }
std::uint32_t maxTextureSize() { return g_max_texture_size.load(); }

std::uint64_t prepareExportTexture(const TextureData& texture, const std::filesystem::path& assets_root,
                                   std::filesystem::path& dds) {
    dds.clear();
    if (!textureCacheWritable() || g_decode_block_compressed.load()) return 0;
    std::uint64_t editor_key = 0;
    std::uint64_t portable_key = 0;
    if (isLazyTexture(texture)) {
        prepareLazyTexture(texture);  // la comprime si aun no lo esta
        editor_key = lazyTextureKey(texture, std::filesystem::path());
        portable_key = lazyTextureKey(texture, assets_root);
    } else if (!texture.encoded.empty()) {
        if (isDds(texture.encoded.data(), texture.encoded.size())) return 0;
        editor_key = portable_key =
            textureCacheKey(texture.encoded.data(), texture.encoded.size(), texture.height_map, texture.usage);
        if (!isTextureCached(editor_key)) {
            TextureData copy = texture;
            std::mutex log_mutex;
            decodeTexture(copy, log_mutex);  // la comprime y la guarda
        }
    }
    if (editor_key == 0 || portable_key == 0 || !isTextureCached(editor_key)) return 0;
    dds = cachedTexturePath(editor_key);
    return portable_key;
}

void assignTextureUsage(ModelData& model) {
    const auto set = [&](std::int32_t index, TextureUsage usage) {
        if (index < 0 || static_cast<std::size_t>(index) >= model.textures.size()) return;
        TextureUsage& current = model.textures[static_cast<std::size_t>(index)].usage;
        if (current == TextureUsage::Unknown || current == usage) {
            current = usage;
        } else if (current == TextureUsage::Normal || usage == TextureUsage::Normal) {
            current = TextureUsage::Normal;
        } else {
            current = TextureUsage::PreciseData;  // color y datos a la vez: BC7
        }
    };
    for (const MaterialData& material : model.materials) {
        set(material.albedo_texture, TextureUsage::Color);
        set(material.emissive_texture, TextureUsage::Color);
        set(material.normal_texture, TextureUsage::Normal);
        set(material.metallic_roughness_texture, TextureUsage::Data);
        // Con parallax, la altura va en el G de la oclusion: BC1 la escalona.
        set(material.occlusion_texture, material.height_scale > 0.0f ? TextureUsage::PreciseData : TextureUsage::Data);
    }
}

void finalizeModel(ModelData& model, const std::string& label) {
    assignTextureUsage(model);
    decodeTextures(model);
    if (model.indices.empty()) {
        throw std::runtime_error("El modelo " + label + " no tiene triangulos.");
    }
}

namespace {
std::mutex g_resolver_mutex;
TextureResolver g_texture_resolver;
TextureKeyResolver g_texture_key_resolver;
}  // namespace

void setTextureKeyResolver(TextureKeyResolver resolver) {
    const std::lock_guard<std::mutex> lock(g_resolver_mutex);
    g_texture_key_resolver = std::move(resolver);
}

std::uint64_t resolveTextureKey(const std::string& source, const std::filesystem::path& portable_root) {
    TextureKeyResolver resolver;
    {
        const std::lock_guard<std::mutex> lock(g_resolver_mutex);
        resolver = g_texture_key_resolver;
    }
    return resolver ? resolver(source, portable_root) : 0;
}

bool isLazyTexture(const TextureData& texture) {
    return texture.pixels.empty() && texture.encoded.empty() && !texture.source_path.empty();
}

void setTextureResolver(TextureResolver resolver) {
    const std::lock_guard<std::mutex> lock(g_resolver_mutex);
    g_texture_resolver = std::move(resolver);
}

bool resolveLazyTexture(const TextureData& lazy, TextureData& out, TextureTail* tail) {
    if (tail != nullptr) tail->skipped = 0;
    out = TextureData{};
    out.name = lazy.name;
    out.height_map = lazy.height_map;
    out.usage = lazy.usage;
    // Movil: la version ASTC/ETC2 del paquete (MobileTextures.h), si esta.
    if (mobileTextureCacheActive() && loadMobileTexture(lazy, out)) {
        out.name = lazy.name;
        limitTextureSize(out, g_max_texture_size.load());
        return true;
    }
    TextureResolver resolver;
    {
        const std::lock_guard<std::mutex> lock(g_resolver_mutex);
        resolver = g_texture_resolver;
    }
    std::mutex log_mutex;
    const bool compress = textureCompressionEnabled() && !g_decode_block_compressed.load();
    // Una receta con clave (de las fechas de sus archivos): de la cache sin
    // hacerla.
    const std::uint64_t recipe_key =
        compress ? textureKeyWithUsage(resolveTextureKey(lazy.source_path, texturePortableRoot()), lazy.usage) : 0;
    if (recipe_key != 0 && loadCachedTexture(recipe_key, out, tail)) {
        out.name = lazy.name;
        out.usage = lazy.usage;
        limitTextureSize(out, g_max_texture_size.load());
        return true;
    }
    if (resolver && resolver(lazy.source_path, out)) {
        out.usage = lazy.usage;
        // Hecha por el resolvedor (ya decodificada): comprimida como las
        // demas y con el tamano maximo (en el juego, solo si ya venia hecha).
        if (compress && textureCacheWritable() && out.format == TextureFormat::Rgba8 &&
            std::max(out.width, out.height) >= 64) {
            const std::uint64_t key =
                recipe_key != 0 ? recipe_key : textureCacheKey(out.pixels.data(), out.pixels.size(), false, out.usage);
            if (recipe_key != 0 || !loadCachedTexture(key, out)) {
                if (beginTextureCompression(key)) {
                    compressTexture(out, key);
                    endTextureCompression(key);
                } else if (!loadCachedTexture(key, out)) {
                    compressTexture(out, key);  // (el otro hilo no pudo)
                }
            }
        }
        limitTextureSize(out, g_max_texture_size.load());
        return !out.pixels.empty();
    }
    // Un archivo: decodeTexture mira la cache por su ruta y fecha (sin leerlo)
    // y si no esta lo lee, lo comprime y lo guarda.
    out.source_path = lazy.source_path;
    if (!vfs::exists(sourceFilePath(lazy.source_path))) return false;
    const bool ok = decodeTexture(out, log_mutex, tail);
    out.source_path.clear();
    return ok;
}

float fileUnitScale(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension != ".fbx") return 1.0f;  // glTF en metros; OBJ sin unidades
    if (useUfbx(path)) return detail::ufbxFileUnitScale(path);
    Assimp::Importer importer;
    readThroughVfs(importer, path);
    // Sin postproceso: solo la cabecera y los metadatos.
    const aiScene* scene = importer.ReadFile(utf8(path), 0);
    return scene != nullptr ? sceneUnitScale(*scene) : 1.0f;
}

void scaleModel(ModelData& model, float scale) {
    if (!(scale > 0.0f) || scale == 1.0f) return;
    // Cada transformacion L pasa a S L S^-1 (S uniforme): su traslacion se
    // escala y su giro y escala se quedan. Los vertices, por S.
    const auto scaleTranslation = [scale](core::Mat4& m) {
        m.m[3][0] *= scale;
        m.m[3][1] *= scale;
        m.m[3][2] *= scale;
    };
    for (SkinnedVertex& v : model.vertices) v.position = v.position * scale;
    for (BlendShape& shape : model.blend_shapes) {
        for (Vec3& delta : shape.position_deltas) delta = delta * scale;
        for (BlendShapeInBetween& in_between : shape.in_betweens) {
            for (Vec3& delta : in_between.position_deltas) delta = delta * scale;
        }
    }
    for (Node& n : model.nodes) scaleTranslation(n.local);
    for (Bone& b : model.bones) scaleTranslation(b.offset);
    for (AnimationClip& clip : model.animations) {
        for (AnimationChannel& c : clip.channels) {
            for (VectorKey& k : c.positions) k.value = k.value * scale;
        }
    }
    const auto scaleBounds = [scale](std::vector<SubMesh>& list) {
        for (SubMesh& s : list) {
            s.bounds_min = s.bounds_min * scale;
            s.bounds_max = s.bounds_max * scale;
        }
    };
    scaleBounds(model.submeshes);
    for (MeshLod& lod : model.lods) scaleBounds(lod.submeshes);
}

std::vector<AnimationClip> loadAnimationClips(const std::filesystem::path& path, const std::vector<Node>& target,
                                              std::string* error, float scale, bool convert_units) {
    if (useUfbx(path)) return detail::ufbxLoadAnimationClips(path, target, error, scale, convert_units);
    std::vector<AnimationClip> clips;
    Assimp::Importer importer;
    importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_PRESERVE_PIVOTS, false);
    // Sin postproceso de mallas: solo hacen falta los nodos y las pistas. Un
    // archivo sin malla sale "incompleto" para assimp: vale si trae animaciones.
    readThroughVfs(importer, path);
    const aiScene* scene = importer.ReadFile(utf8(path), 0);
    // Sin validacion: las pistas nulas o sin claves de una toma rota se quitan
    // aqui (con aviso) en vez de romper la conversion.
    if (scene != nullptr) {
        for (const std::string& note : repairAnimations(*const_cast<aiScene*>(scene))) {
            std::cerr << "[Modelo] " << path.filename().string() << ": " << note << "\n";
        }
    }
    if (scene == nullptr || scene->mNumAnimations == 0) {
        if (error != nullptr) {
            *error = scene == nullptr ? std::string(importer.GetErrorString()) : std::string("el archivo no tiene animaciones");
        }
        return clips;
    }
    const float position_scale = scale * (convert_units ? sceneUnitScale(*scene) : 1.0f);
    std::unordered_map<std::string, std::int32_t> by_name;
    for (std::size_t i = 0; i < target.size(); ++i) by_name.emplace(target[i].name, static_cast<std::int32_t>(i));
    for (unsigned int a = 0; a < scene->mNumAnimations; ++a) {
        const aiAnimation& animation = *scene->mAnimations[a];
        const double ticks_per_second = (animation.mTicksPerSecond > 0.0) ? animation.mTicksPerSecond : 25.0;
        const auto to_seconds = [ticks_per_second](double ticks) { return static_cast<float>(ticks / ticks_per_second); };
        AnimationClip clip{};
        clip.name = animation.mName.C_Str();
        clip.duration = to_seconds(animation.mDuration);
        for (unsigned int c = 0; c < animation.mNumChannels; ++c) {
            const aiNodeAnim& source = *animation.mChannels[c];
            const auto it = by_name.find(source.mNodeName.C_Str());
            if (it == by_name.end()) continue;
            AnimationChannel channel{};
            channel.node = it->second;
            for (unsigned int k = 0; k < source.mNumPositionKeys; ++k) {
                channel.positions.push_back(
                    {to_seconds(source.mPositionKeys[k].mTime), toVec3(source.mPositionKeys[k].mValue) * position_scale});
            }
            for (unsigned int k = 0; k < source.mNumRotationKeys; ++k) {
                channel.rotations.push_back({to_seconds(source.mRotationKeys[k].mTime), toQuat(source.mRotationKeys[k].mValue)});
            }
            for (unsigned int k = 0; k < source.mNumScalingKeys; ++k) {
                channel.scales.push_back({to_seconds(source.mScalingKeys[k].mTime), toVec3(source.mScalingKeys[k].mValue)});
            }
            clip.channels.push_back(std::move(channel));
        }
        if (!clip.channels.empty()) clips.push_back(std::move(clip));
    }
    if (clips.empty() && error != nullptr) *error = "ninguna pista coincide con los huesos del personaje";
    return clips;
}

void setFbxLoader(FbxLoader loader) { g_fbx_loader.store(loader); }
FbxLoader fbxLoader() { return g_fbx_loader.load(); }
void setImportBlendShapes(bool enabled) { g_import_blend_shapes.store(enabled); }
bool importBlendShapes() { return g_import_blend_shapes.load(); }

void setImportBlendShapeMeshes(bool enabled) { g_import_blend_shape_meshes.store(enabled); }
bool importBlendShapeMeshes() { return g_import_blend_shape_meshes.load(); }

namespace {
// Los destinos de una forma, en el orden de blendShapeTargetWeights: el suyo
// (peso 1) y sus intermedias.
template <typename Fn>
void forEachTarget(const BlendShape& shape, Fn&& fn) {
    fn(shape.vertices, shape.position_deltas, shape.normal_deltas);
    for (const BlendShapeInBetween& in_between : shape.in_betweens) {
        fn(in_between.vertices, in_between.position_deltas, in_between.normal_deltas);
    }
}
}  // namespace

std::uint32_t blendShapeTargetCount(const ModelData& model) {
    std::size_t count = 0;
    for (const BlendShape& shape : model.blend_shapes) count += 1 + shape.in_betweens.size();
    return static_cast<std::uint32_t>(count);
}

bool blendShapeTargetWeights(const ModelData& model, const float* weights, std::size_t count,
                             std::vector<float>& targets) {
    targets.assign(blendShapeTargetCount(model), 0.0f);
    bool any = false;
    std::size_t t = 0;
    for (std::size_t s = 0; s < model.blend_shapes.size(); ++s) {
        const BlendShape& shape = model.blend_shapes[s];
        const float w = s < count && weights != nullptr && std::isfinite(weights[s]) ? weights[s] : 0.0f;
        const std::size_t first = t;
        t += 1 + shape.in_betweens.size();
        if (w == 0.0f) continue;
        any = true;
        if (shape.in_betweens.empty()) {
            targets[first] = w;
            continue;
        }
        // Destinos ordenados por peso de canal: base (0), intermedias, la forma
        // (1). Entre dos consecutivos, lineal; fuera de [0, 1], el tramo del
        // extremo (como el FBX SDK y Unity).
        struct Stop {
            float at;
            std::int64_t target;  // -1 = la base
        };
        std::vector<Stop> stops;
        stops.reserve(shape.in_betweens.size() + 2);
        stops.push_back({0.0f, -1});
        for (std::size_t k = 0; k < shape.in_betweens.size(); ++k) {
            stops.push_back({shape.in_betweens[k].weight, static_cast<std::int64_t>(first + 1 + k)});
        }
        stops.push_back({1.0f, static_cast<std::int64_t>(first)});
        std::stable_sort(stops.begin(), stops.end(), [](const Stop& a, const Stop& b) { return a.at < b.at; });
        std::size_t seg = 0;
        while (seg + 2 < stops.size() && w > stops[seg + 1].at) ++seg;
        const Stop& a = stops[seg];
        const Stop& b = stops[seg + 1];
        const float span = b.at - a.at;
        const float f = span > 1e-6f ? (w - a.at) / span : 1.0f;
        if (a.target >= 0) targets[static_cast<std::size_t>(a.target)] += 1.0f - f;
        if (b.target >= 0) targets[static_cast<std::size_t>(b.target)] += f;
    }
    return any;
}

PackedBlendShapes packBlendShapes(const ModelData& model) {
    PackedBlendShapes packed;
    packed.targets = blendShapeTargetCount(model);
    const std::size_t vertex_count = model.vertices.size();
    if (model.blend_shapes.empty() || vertex_count == 0) return packed;
    // Cuantas entradas tiene cada vertice y luego, por orden, cada una.
    std::vector<std::uint32_t> counts(vertex_count, 0);
    for (const BlendShape& shape : model.blend_shapes) {
        forEachTarget(shape, [&](const std::vector<std::uint32_t>& vertices, const std::vector<Vec3>& deltas,
                                 const std::vector<Vec3>&) {
            for (std::size_t i = 0; i < vertices.size() && i < deltas.size(); ++i) {
                if (vertices[i] < vertex_count) ++counts[vertices[i]];
            }
        });
    }
    packed.offsets.assign(vertex_count + 1, 0);
    for (std::size_t v = 0; v < vertex_count; ++v) packed.offsets[v + 1] = packed.offsets[v] + counts[v];
    const std::uint32_t total = packed.offsets[vertex_count];
    if (total == 0) {
        packed.offsets.clear();
        return packed;
    }
    packed.entries.assign(static_cast<std::size_t>(total) * 8, 0.0f);
    packed.reach.assign(packed.targets, 0.0f);
    std::vector<std::uint32_t> cursor(packed.offsets.begin(), packed.offsets.end() - 1);
    std::uint32_t target = 0;
    for (const BlendShape& shape : model.blend_shapes) {
        forEachTarget(shape, [&](const std::vector<std::uint32_t>& vertices, const std::vector<Vec3>& deltas,
                                 const std::vector<Vec3>& normals) {
            const bool has_normals = normals.size() == vertices.size();
            for (std::size_t i = 0; i < vertices.size() && i < deltas.size(); ++i) {
                const std::uint32_t v = vertices[i];
                if (v >= vertex_count) continue;
                float* e = packed.entries.data() + static_cast<std::size_t>(cursor[v]++) * 8;
                e[0] = deltas[i].x;
                e[1] = deltas[i].y;
                e[2] = deltas[i].z;
                e[3] = std::bit_cast<float>(target);
                packed.reach[target] = std::max(packed.reach[target], core::length(deltas[i]));
                if (has_normals) {
                    e[4] = normals[i].x;
                    e[5] = normals[i].y;
                    e[6] = normals[i].z;
                    e[7] = 1.0f;  // esta entrada mueve la normal (se renormaliza)
                }
            }
            ++target;
        });
    }
    return packed;
}

float blendShapeReach(const std::vector<float>& reach, const std::vector<float>& target_weights) {
    float out = 0.0f;
    for (std::size_t t = 0; t < reach.size() && t < target_weights.size(); ++t) {
        out += reach[t] * std::abs(target_weights[t]);
    }
    return out;
}

void applyPackedBlendShapes(const ModelData& model, const PackedBlendShapes& packed, const float* target_weights,
                            SkinnedVertex* out) {
    const std::size_t vertex_count = model.vertices.size();
    const bool any = !packed.empty() && packed.offsets.size() == vertex_count + 1;
    for (std::size_t v = 0; v < vertex_count; ++v) {
        SkinnedVertex vertex = model.vertices[v];
        if (any && packed.offsets[v] != packed.offsets[v + 1]) {
            // La misma cuenta que morph.comp (en el mismo orden).
            Vec3 position = vertex.position;
            Vec3 normal = vertex.normal;
            bool normal_moved = false;
            for (std::uint32_t k = packed.offsets[v]; k < packed.offsets[v + 1]; ++k) {
                const float* e = packed.entries.data() + static_cast<std::size_t>(k) * 8;
                const std::uint32_t t = std::bit_cast<std::uint32_t>(e[3]);
                const float w = t < packed.targets ? target_weights[t] : 0.0f;
                if (w == 0.0f) continue;
                position = position + Vec3{e[0], e[1], e[2]} * w;
                if (e[7] != 0.0f) {
                    normal = normal + Vec3{e[4], e[5], e[6]} * w;
                    normal_moved = true;
                }
            }
            vertex.position = position;
            if (normal_moved) {
                const float length = core::length(normal);
                if (length > 1e-12f) vertex.normal = normal * (1.0f / length);
            }
        }
        out[v] = vertex;
    }
}

std::vector<SkinnedVertex> applyBlendShapes(const ModelData& model, const std::vector<float>& weights) {
    std::vector<SkinnedVertex> vertices = model.vertices.get();
    std::vector<bool> touched(vertices.size(), false);
    // Pesos por destino (con las intermedias): cada destino, su lista.
    std::vector<float> target_weights;
    blendShapeTargetWeights(model, weights.data(), weights.size(), target_weights);
    std::size_t t = 0;
    for (const BlendShape& shape : model.blend_shapes) {
        forEachTarget(shape, [&](const std::vector<std::uint32_t>& list, const std::vector<Vec3>& deltas,
                                 const std::vector<Vec3>& normal_deltas) {
            const float weight = target_weights[t++];
            if (weight == 0.0f) return;
            const bool normals = normal_deltas.size() == list.size();
            for (std::size_t i = 0; i < list.size() && i < deltas.size(); ++i) {
                const std::uint32_t v = list[i];
                if (v >= vertices.size()) continue;
                vertices[v].position = vertices[v].position + deltas[i] * weight;
                if (normals) {
                    vertices[v].normal = vertices[v].normal + normal_deltas[i] * weight;
                    touched[v] = true;
                }
            }
        });
    }
    for (std::size_t v = 0; v < vertices.size(); ++v) {
        if (!touched[v]) continue;
        const float length = core::length(vertices[v].normal);
        if (length > 1e-12f) vertices[v].normal = vertices[v].normal * (1.0f / length);
    }
    return vertices;
}

float sampleBlendShapeTrack(const BlendShapeTrack& track, float time) {
    if (track.keys.empty()) return 0.0f;
    if (time <= track.keys.front().time) return track.keys.front().weight;
    if (time >= track.keys.back().time) return track.keys.back().weight;
    const auto next = std::upper_bound(track.keys.begin(), track.keys.end(), time,
                                       [](float t, const BlendShapeKey& key) { return t < key.time; });
    const BlendShapeKey& b = *next;
    const BlendShapeKey& a = *(next - 1);
    const float span = b.time - a.time;
    const float f = span > 0.0f ? (time - a.time) / span : 0.0f;
    return a.weight + (b.weight - a.weight) * f;
}

std::int32_t findBlendShape(const ModelData& model, const std::string& name) {
    for (std::size_t i = 0; i < model.blend_shapes.size(); ++i) {
        if (model.blend_shapes[i].name == name) return static_cast<std::int32_t>(i);
    }
    return -1;
}

ModelData loadModel(const std::filesystem::path& path, bool force_static) {
    const auto start = std::chrono::steady_clock::now();
    // La version estatica es otro resultado: cache aparte.
    // Con ufbx tambien aparte: cambiar de cargador no reutiliza la del otro.
    const std::filesystem::path cache_path = path.string() + (useUfbx(path) ? ".ufbx" : "") +
                                             (force_static ? ".static.cramcache" : ".cramcache");

    ModelData model{};
    StageTimer timer;
    if (readModelCache(cache_path, path, model)) {
        timer.lap("lectura de la cache");
        std::cout << "[Modelo] " << model.name << " leido de la cache\n";
    } else {
        std::string extension = path.extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        // Los OBJ (escenarios enormes) van por el lector propio en paralelo;
        // el resto de formatos, por assimp.
        std::cout << "[Modelo] Importando " << path.filename().string()
                  << " (solo la primera vez; despues se lee de la cache)...\n";
        model = (extension == ".obj") ? loadObj(path)
                : useUfbx(path)       ? detail::importFbxWithUfbx(path, force_static, false, {})
                                      : importWithAssimp(path, force_static);
        try {
            writeModelCache(cache_path, path, model);
            std::cout << "[Modelo] Cache guardada en " << cache_path.string() << "\n";
        } catch (const std::exception& e) {
            std::cerr << "[Modelo] Aviso: no se pudo guardar la cache: " << e.what() << "\n";
        }
    }

    assignTextureUsage(model);
    decodeTextures(model);
    timer.lap("lectura y decodificacion de texturas");

    if (model.indices.empty()) {
        throw std::runtime_error("El modelo " + utf8(path) + " no tiene triangulos.");
    }

    const float seconds =
        std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[Modelo] Cargado en " << seconds << " s\n";

    std::cout << "[Modelo] " << model.name << ": " << model.vertices.size() << " vertices, "
              << model.indices.size() / 3 << " triangulos, " << model.bones.size() << " huesos, "
              << model.submeshes.size() << " submallas, " << model.textures.size()
              << " texturas, " << model.animations.size() << " animaciones\n";
    for (const AnimationClip& clip : model.animations) {
        std::cout << "[Modelo]   animacion \"" << clip.name << "\": " << clip.duration << " s, "
                  << clip.channels.size() << " pistas\n";
    }

    return model;
}

}  // namespace cramion::asset
