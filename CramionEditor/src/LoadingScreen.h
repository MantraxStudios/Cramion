#ifndef CRAMION_EDITOR_LOADING_SCREEN_H
#define CRAMION_EDITOR_LOADING_SCREEN_H

// Pantalla de carga del arranque: en el editor, el logo, una barra y el
// porcentaje de shaders compilados; en el juego exportado (banner_only), solo
// el banner del motor a toda la ventana, igual que lo sigue pintando despues
// el juego con Vulkan (una sola intro, sin saltos). Se pinta con GDI+ porque
// se muestra mientras Vulkan todavia se esta creando; ademas atiende los
// mensajes de la ventana para que Windows no la marque "No responde".
// En Linux se pinta con Xlib (XPutImage) en la ventana de X.

#include "PlatformWindow.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace Gdiplus {
class Bitmap;
}

namespace cramion::editor {

// Fondo del banner del motor (player_banner.png) cuando no se puede leer el
// color del borde de la imagen: el mismo en la pantalla de GDI y en el juego.
// Negro, como el borde del banner del motor (antes {12, 14, 17}: al maximizar,
// las franjas que dejaba el banner ajustado se veian azuladas junto al negro).
inline constexpr unsigned char kBannerBackground[3] = {0, 0, 0};

// Parte central de la imagen del banner (fraccion del ancho y del alto) que
// siempre se ve: el logo y el texto.
inline constexpr float kBannerSafeArea = 0.6f;

// Rectangulo de la imagen del banner en la ventana.
struct BannerRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

// Banner a pantalla completa: cubre toda la ventana (como "cover" en CSS) y
// recorta lo que sobra por los lados o por arriba y abajo, sin recortar nunca
// el centro de la imagen (kBannerSafeArea). En pantallas muy alargadas (un
// movil en vertical, 32:9) lo que la imagen no llega a cubrir se pinta con el
// color de su borde (bannerEdgeColor), asi que tampoco se nota.
inline BannerRect bannerFillRect(float window_w, float window_h, float image_w, float image_h) {
    if (window_w <= 0.0f || window_h <= 0.0f || image_w <= 0.0f || image_h <= 0.0f) return {};
    const float cover = std::max(window_w / image_w, window_h / image_h);
    const float contain = std::min(window_w / image_w, window_h / image_h);
    const float safe = std::min(window_w / (image_w * kBannerSafeArea), window_h / (image_h * kBannerSafeArea));
    const float scale = std::max(contain, std::min(cover, safe));
    const float w = image_w * scale;
    const float h = image_h * scale;
    return {(window_w - w) * 0.5f, (window_h - h) * 0.5f, w, h};
}

// Color del borde de una imagen RGBA8 (media del contorno; lo transparente,
// sobre kBannerBackground): el fondo del banner.
inline std::array<unsigned char, 3> bannerEdgeColor(const unsigned char* rgba, unsigned width, unsigned height) {
    std::array<unsigned char, 3> out{kBannerBackground[0], kBannerBackground[1], kBannerBackground[2]};
    if (rgba == nullptr || width == 0 || height == 0) return out;
    double sum[3] = {0.0, 0.0, 0.0};
    double count = 0.0;
    const auto add = [&](unsigned x, unsigned y) {
        const unsigned char* p = rgba + (static_cast<std::size_t>(y) * width + x) * 4;
        const double a = p[3] / 255.0;
        for (int c = 0; c < 3; ++c) sum[c] += p[c] * a + kBannerBackground[c] * (1.0 - a);
        count += 1.0;
    };
    for (unsigned x = 0; x < width; ++x) {
        add(x, 0);
        if (height > 1) add(x, height - 1);
    }
    for (unsigned y = 1; y + 1 < height; ++y) {
        add(0, y);
        if (width > 1) add(width - 1, y);
    }
    for (int c = 0; c < 3; ++c) {
        out[static_cast<std::size_t>(c)] = static_cast<unsigned char>(std::clamp(sum[c] / count + 0.5, 0.0, 255.0));
    }
    return out;
}

class LoadingScreen {
public:
    LoadingScreen(HWND window, const std::filesystem::path& image, bool banner_only = false);
    ~LoadingScreen();

    LoadingScreen(const LoadingScreen&) = delete;
    LoadingScreen& operator=(const LoadingScreen&) = delete;

    // fraction: 0..1. Repinta como mucho ~60 veces por segundo.
    void show(float fraction, const char* status);

    // Fondo del banner: el color del borde de la imagen (kBannerBackground si
    // no se pudo leer). El juego lo sigue usando al pintarlo con Vulkan.
    std::array<unsigned char, 3> background() const { return background_color_; }

private:
    void paint(float fraction, const std::wstring& text);

    HWND window_ = nullptr;
    bool banner_only_ = false;
    int painted_width_ = 0;
    int painted_height_ = 0;
    std::array<unsigned char, 3> background_color_{kBannerBackground[0], kBannerBackground[1], kBannerBackground[2]};
#if defined(_WIN32)
    void paintBackground(HDC dc, int w, int h);

    ULONG_PTR gdiplus_token_ = 0;
    std::unique_ptr<Gdiplus::Bitmap> image_;
    // El fondo ya compuesto (color + imagen escalada) para el tamano de la
    // ventana; se recompone si cambia.
    HBITMAP background_ = nullptr;
    int background_width_ = 0;
    int background_height_ = 0;
    float image_bottom_ = 0.0f;
#elif !defined(__ANDROID__)
    // Linux: la imagen en RGBA8 y el fondo ya compuesto (fondo + imagen
    // escalada) para el tamano de la ventana; se recompone si cambia.
    std::vector<unsigned char> image_rgba_;
    unsigned image_width_ = 0;
    unsigned image_height_ = 0;
    std::vector<std::uint32_t> background_;
    void* gc_ = nullptr;    // GC de Xlib
    void* font_ = nullptr;  // XFontStruct*
    float image_bottom_ = 0.0f;
#endif
    std::chrono::steady_clock::time_point last_paint_{};
    bool painted_ = false;
};

// Crashes: guarda un minidump y un informe en %LOCALAPPDATA%/Cramion/Crashes
// (Linux: senales SIGSEGV/SIGABRT/... con la pila de backtrace() en
// ~/.local/share/Cramion/Crashes, sin minidump)
// y avisa con un mensaje (donde fallo y donde quedo el informe).
// Tambien std::terminate, abort(), virtuales puras y parametros no validos.
// El informe lleva la pila con funciones y lineas (si esta el .pdb), el
// contexto (setCrashContext), la memoria y las ultimas lineas del registro.
void installCrashHandler(const std::string& app_name);
// Una linea del registro para el informe (se guardan las ultimas 80).
void crashBreadcrumb(const std::string& line);
// Dato del contexto para el informe (version, GPU, escena, proyecto...).
void setCrashContext(const std::string& key, const std::string& value);
// Archivo de registro cuyo final va al informe si no hay migas de pan.
void setCrashLogFile(const std::filesystem::path& file);
// Informe del cierre anterior de esta aplicacion (vacio si no hubo); lo
// devuelve una sola vez.
std::filesystem::path pendingCrashReport(const std::string& app_name);
std::string readCrashReport(const std::filesystem::path& report);
// Provoca un cierre para probar el informe: 0 acceso no valido, 1 abort,
// 2 terminate.
void testCrash(int kind);

// Carpeta %LOCALAPPDATA%/Cramion/<sub> (creada). En Android, dentro de los
// datos internos de la app; en Linux, $XDG_DATA_HOME/Cramion/<sub>
// (~/.local/share/Cramion).
std::filesystem::path localDataFolder(const std::filesystem::path& sub);

#if defined(__ANDROID__)
// Android: la pantalla de carga se pinta con el renderizador y ImGui en
// cuanto existen (antes, show() no hace nada).
void setLoadingPainter(std::function<void(float fraction, const char* status)> painter);
#endif

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_LOADING_SCREEN_H
