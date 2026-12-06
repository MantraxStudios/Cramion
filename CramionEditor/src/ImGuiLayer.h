#ifndef CRAMION_EDITOR_IMGUI_LAYER_H
#define CRAMION_EDITOR_IMGUI_LAYER_H

#include "PlatformWindow.h"

#include <CramionFX/CramionFX.h>

#include <imgui.h>

#include "Theme.h"  // colores con nombre y widgets del tema (todo el editor)

#include <chrono>
#include <cstdint>
#include <array>
#include <type_traits>
#include <filesystem>
#include <future>
#include <string>
#include <unordered_map>
#include <vector>

namespace cramion::editor {

// VkDescriptorSet <-> ImTextureID. En 64 bits el handle es un puntero; en 32
// bits (armeabi-v7a) un uint64_t, y reinterpret_cast no vale para los dos.
template <typename Handle>
ImTextureID toTextureId(Handle handle) {
    if constexpr (std::is_pointer_v<Handle>) {
        return static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(handle));
    } else {
        return static_cast<ImTextureID>(handle);
    }
}
template <typename Set = VkDescriptorSet>
Set toDescriptorSet(ImTextureID id) {
    if constexpr (std::is_pointer_v<Set>) {
        return reinterpret_cast<Set>(static_cast<std::uintptr_t>(id));
    } else {
        return static_cast<Set>(id);
    }
}

// Iconos del editor: los PNG de CramionEditor/assets/gizmos (glifos blancos
// sobre transparente: se tinen con el color que se quiera). El orden es el de
// sus nombres de archivo (01_move.png ... 33_folder_open.png).
enum class Icon : int {
    Move = 0,
    Rotate,
    Scale,
    PointLight,
    DirectionalLight,
    SpotLight,
    AreaLight,
    AmbientLight,
    AudioSource,
    AudioListener,
    ColliderSphere,
    ColliderBox,
    ColliderCapsule,
    ColliderMesh,
    MeshRenderer,
    SkinnedMesh,
    Camera,
    ParticleSystem,
    Rigidbody,
    CharacterController,
    NavMeshAgent,
    NavMeshObstacle,
    ReflectionProbe,
    LightProbe,
    Decal,
    Terrain,
    FogVolume,
    TriggerVolume,
    Joint,
    Waypoint,
    AssetBrowser,
    FolderClosed,
    FolderOpen,
    Count
};

// Dear ImGui sobre el renderizador: comparte su dispositivo, su cola y su
// swapchain (backend de Vulkan con renderizado dinamico) y se dibuja en su
// ultimo pase (VulkanRenderer::setOverlayCallback). La ventana es la de
// CramionDM (backend de Win32 por su gancho de mensajes).
class ImGuiLayer {
public:
    void initialize(HWND hwnd, gfx::VulkanRenderer& renderer);
    // Android (sin backend de plataforma): escala de la interfaz (densidad de
    // la pantalla) antes de initialize, y el tamano en pixeles cada vez que cambie.
    void setContentScale(float scale) { content_scale_ = scale; }
    void setDisplaySize(std::uint32_t width, std::uint32_t height) {
        display_width_ = width;
        display_height_ = height;
    }
    void shutdown();

#if defined(__linux__) && !defined(__ANDROID__)
    // Linux (sin backend de plataforma de ImGui): la ventana (portapapeles,
    // forma del cursor y tamano) y sus eventos (raton, teclado, texto, foco).
    void setWindow(dm::Window* window);
    void onEvent(const dm::Event& event);
#endif

    // Entre beginFrame() y endFrame() se construye la interfaz; endFrame()
    // la deja lista para que el renderizador la dibuje en drawFrame().
    void beginFrame();
    void endFrame();

    // La imagen de una vista (0 = Escena, 1 = Juego; VulkanRenderer::
    // setViewSlot) como textura de ImGui. Se vuelve a registrar si el
    // renderizador la recreo (ventana redimensionada).
    ImTextureID viewTexture(std::uint32_t slot);
    // Una Render Texture del renderizador (vista previa); 0 si no existe.
    ImTextureID renderTexture(std::int32_t id);

    // Icono del editor (0 si no se pudo cargar: quien lo usa dibuja algo en
    // su lugar).
    ImTextureID icon(Icon id) const { return icons_[static_cast<std::size_t>(id)]; }
    // Logo del motor (assets/icon.png): barra de menus y Hub. 0 si falta.
    ImTextureID logo() const { return logo_; }
    // Banner del motor (player_banner.png, 1920x1080): dialogo de carga. 0 si falta.
    ImTextureID banner() const { return banner_; }
    // Fuente monoespaciada (Cascadia Mono o Consolas, con los simbolos de
    // Segoe UI Symbol): la terminal. nullptr si no hay ninguna.
    ImFont* monoFont() const { return mono_font_; }
    // Dibuja un icono en una lista de dibujo (tenido con `tint`).
    void drawIcon(ImDrawList* draw, Icon id, ImVec2 min, float size, ImU32 tint) const;
    // Widget: el icono como imagen (tamano en pixeles).
    void image(Icon id, float size, ImU32 tint = IM_COL32_WHITE) const;

    // Miniatura de una imagen de disco (PNG, JPG, TGA, HDR...). La primera
    // vez se decodifica en otro hilo y devuelve 0 hasta que esta lista (se
    // suben unas pocas por frame para no dar tirones). Si el archivo cambia,
    // se rehace.
    // `size` (opcional) recibe su tamano en pixeles (para no deformarla).
    ImTextureID thumbnail(const std::filesystem::path& file, ImVec2* size = nullptr);
    // La imagen a su tamano (hasta 2048): la interfaz del juego y el banner.
    ImTextureID image(const std::filesystem::path& file, ImVec2* size = nullptr);
    // Fuente de la UI del juego desde un .ttf/.otf (Assets): se carga la
    // primera vez (el atlas dinamico de ImGui la rasteriza a cada tamano, asi
    // que se ve nitida a cualquier escala). nullptr si no se pudo.
    ImFont* uiFont(const std::filesystem::path& file);
    // Lo mismo con la ruta de la UI tal cual (relativa a `assets_root`): la
    // ruta completa y la clave se calculan una vez por imagen o fuente y se
    // guardan, en vez de construir un std::filesystem::path (y pasarlo a
    // UTF-16 o normalizarlo) en cada comando de dibujo de cada frame.
    ImTextureID uiImage(const std::filesystem::path& assets_root, const std::string& relative, ImVec2* size = nullptr);
    ImFont* uiFont(const std::filesystem::path& assets_root, const std::string& relative);
    // Una vez por frame: sube las miniaturas decodificadas y libera las que
    // hace tiempo que no se usan.
    void updateThumbnails();
    // Recarga en caliente: algo cambio en Assets/. Las imagenes ya cargadas
    // (miniaturas y la UI del juego) miran su fecha la proxima vez que se
    // usan, sin esperar a su revision de cada 1,5 s.
    void recheckImages();

private:
    void applyStyle(float dpi_scale);

    gfx::VulkanRenderer* renderer_ = nullptr;
    VkDevice device_ = VK_NULL_HANDLE;
    VkFormat color_format_ = VK_FORMAT_UNDEFINED;  // debe vivir mientras el backend
    std::array<VkDescriptorSet, gfx::VulkanRenderer::kViewSlots> view_sets_{};
    std::array<std::uint64_t, gfx::VulkanRenderer::kViewSlots> view_generations_{};
    std::uint32_t image_count_ = 0;
    std::unordered_map<std::int32_t, std::pair<std::uint64_t, VkDescriptorSet>> render_texture_sets_;

    void loadIcons();
    std::array<ImTextureID, static_cast<std::size_t>(Icon::Count)> icons_{};
    ImTextureID logo_ = 0;
    ImTextureID banner_ = 0;
    ImFont* mono_font_ = nullptr;
    std::unordered_map<std::string, ImFont*> ui_fonts_;
    std::vector<std::uint32_t> icon_textures_;

    struct Thumbnail {
        std::future<bool> decoding;
        struct Pixels {
            std::uint32_t width = 0;
            std::uint32_t height = 0;
            std::vector<std::uint8_t> rgba;
            // Imagen de la interfaz ya en BC7 (cache de texturas): se sube
            // tal cual, con sus mips, en vez de `rgba`.
            asset::TextureData compressed;
        };
        std::shared_ptr<Pixels> pixels;
        std::filesystem::file_time_type stamp{};
        // Ultima vez que se miro la fecha del archivo en disco (no en cada
        // frame: con muchos iconos eran muchas llamadas al sistema).
        std::chrono::steady_clock::time_point stamp_checked{};
        std::uint32_t texture = 0;
        VkDescriptorSet set = VK_NULL_HANDLE;
        ImVec2 size{1.0f, 1.0f};
        bool failed = false;
        std::uint64_t last_used = 0;
        std::uint32_t max_size = 128;
        // La version de movil (ASTC/ETC2) no se pudo subir: la imagen.
        bool no_mobile = false;
    };
    ImTextureID loadTexture(const std::filesystem::path& file, ImVec2* size, std::uint32_t max_size);
    ImTextureID loadTexture(const std::filesystem::path& file, const std::wstring& key, ImVec2* size, std::uint32_t max_size);
    std::unordered_map<std::wstring, Thumbnail> thumbnails_;
    // Rutas de la UI ya resueltas (uiImage/uiFont): la de Assets de la que salen.
    struct UiImageRef {
        std::filesystem::path file;
        std::wstring key;  // la de thumbnails_
    };
    std::filesystem::path ui_refs_root_;
    std::unordered_map<std::string, UiImageRef> ui_image_refs_;
    std::unordered_map<std::string, ImFont*> ui_font_refs_;
    std::uint64_t frame_ = 0;
    std::string ini_path_;
    bool initialized_ = false;
    float content_scale_ = 0.0f;
#if defined(__linux__) && !defined(__ANDROID__)
    dm::Window* window_ = nullptr;
    std::string clipboard_;  // el texto devuelto a ImGui debe seguir vivo
#endif
    std::uint32_t display_width_ = 1;
    std::uint32_t display_height_ = 1;
    std::chrono::steady_clock::time_point last_frame_{};
};

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_IMGUI_LAYER_H
