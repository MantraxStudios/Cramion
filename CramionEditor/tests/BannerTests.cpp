// Prueba del banner del juego a pantalla completa (consola, sin ventana ni
// GPU): bannerFillRect cubre la ventana en las proporciones habituales (sin
// franjas al maximizar), nunca recorta el centro de la imagen y
// bannerEdgeColor da el color del borde. Devuelve 0 si todo va.

#include "../src/LoadingScreen.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace cramion::editor;

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "OK   " : "FALLO", what);
    if (!ok) ++g_failures;
}

bool covers(const BannerRect& r, float w, float h) {
    return r.x <= 0.5f && r.y <= 0.5f && r.x + r.w >= w - 0.5f && r.y + r.h >= h - 0.5f;
}

// La parte central de la imagen (kBannerSafeArea) cabe en la ventana.
bool keepsCenter(const BannerRect& r, float w, float h) {
    const float cw = r.w * kBannerSafeArea;
    const float ch = r.h * kBannerSafeArea;
    const float cx = r.x + (r.w - cw) * 0.5f;
    const float cy = r.y + (r.h - ch) * 0.5f;
    return cx >= -0.5f && cy >= -0.5f && cx + cw <= w + 0.5f && cy + ch <= h + 0.5f;
}

bool centered(const BannerRect& r, float w, float h) {
    return std::fabs((r.x + r.w * 0.5f) - w * 0.5f) < 0.5f && std::fabs((r.y + r.h * 0.5f) - h * 0.5f) < 0.5f;
}

}  // namespace

int main() {
    // El banner del motor: 1672x941 (16:9 aprox.).
    const float iw = 1672.0f;
    const float ih = 941.0f;
    struct Window {
        float w;
        float h;
        const char* name;
        bool must_cover;
    };
    const Window windows[] = {
        {1920.0f, 1080.0f, "1920x1080 (pantalla completa 16:9)", true},
        {1920.0f, 1009.0f, "1920x1009 (maximizada con barra de tareas)", true},
        {2560.0f, 1377.0f, "2560x1377 (maximizada 1440p)", true},
        {1280.0f, 720.0f, "1280x720 (ventana)", true},
        {1920.0f, 1200.0f, "1920x1200 (16:10)", true},
        {1024.0f, 768.0f, "1024x768 (4:3)", true},
        {3440.0f, 1440.0f, "3440x1440 (21:9)", true},
        {5120.0f, 1440.0f, "5120x1440 (32:9)", false},
        {1080.0f, 2400.0f, "1080x2400 (movil en vertical)", false},
        {2400.0f, 1080.0f, "2400x1080 (movil en horizontal)", true},
    };
    for (const Window& win : windows) {
        const BannerRect r = bannerFillRect(win.w, win.h, iw, ih);
        char what[160];
        std::snprintf(what, sizeof(what), "%s: %.0fx%.0f en (%.0f, %.0f)", win.name, r.w, r.h, r.x, r.y);
        const bool ok = centered(r, win.w, win.h) && keepsCenter(r, win.w, win.h) &&
                        std::fabs(r.w / r.h - iw / ih) < 0.001f && (!win.must_cover || covers(r, win.w, win.h));
        check(ok, what);
    }
    // En las proporciones extremas la imagen no puede cubrir sin recortar el
    // centro: al menos llena un lado (lo demas, color del borde).
    {
        const BannerRect r = bannerFillRect(1080.0f, 2400.0f, iw, ih);
        check(r.w >= 1080.0f - 0.5f && r.h < 2400.0f, "movil en vertical: llena el ancho, franjas del color del borde arriba y abajo");
    }
    check(bannerFillRect(0.0f, 720.0f, iw, ih).w == 0.0f && bannerFillRect(1280.0f, 720.0f, 0.0f, ih).w == 0.0f,
          "tamanos nulos: rectangulo vacio");

    // Color del borde: negro en el banner del motor; el de una imagen de
    // color; lo transparente cuenta como el fondo por defecto.
    {
        std::vector<unsigned char> black(16 * 9 * 4, 0);
        for (std::size_t i = 3; i < black.size(); i += 4) black[i] = 255;
        black[(4 * 16 + 8) * 4 + 0] = 255;  // un pixel blanco en el centro no cuenta
        const auto c = bannerEdgeColor(black.data(), 16, 9);
        check(c[0] == 0 && c[1] == 0 && c[2] == 0, "borde negro -> fondo negro (sin franjas azuladas)");
    }
    {
        std::vector<unsigned char> blue(8 * 8 * 4);
        for (std::size_t i = 0; i < blue.size(); i += 4) {
            blue[i + 0] = 10;
            blue[i + 1] = 40;
            blue[i + 2] = 200;
            blue[i + 3] = 255;
        }
        const auto c = bannerEdgeColor(blue.data(), 8, 8);
        check(c[0] == 10 && c[1] == 40 && c[2] == 200, "borde de color -> ese color");
    }
    {
        std::vector<unsigned char> clear(4 * 4 * 4, 255);
        for (std::size_t i = 3; i < clear.size(); i += 4) clear[i] = 0;
        const auto c = bannerEdgeColor(clear.data(), 4, 4);
        check(c[0] == kBannerBackground[0] && c[1] == kBannerBackground[1] && c[2] == kBannerBackground[2],
              "borde transparente -> fondo por defecto");
    }
    {
        const unsigned char one[4] = {50, 60, 70, 255};
        const auto c = bannerEdgeColor(one, 1, 1);
        check(c[0] == 50 && c[1] == 60 && c[2] == 70, "imagen de 1x1");
        const auto none = bannerEdgeColor(nullptr, 0, 0);
        check(none[0] == kBannerBackground[0], "sin imagen -> fondo por defecto");
    }

    std::printf("\n%d fallos\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
