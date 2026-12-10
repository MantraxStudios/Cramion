#include "SplashWindow.h"

#if defined(_WIN32)
#include "LoadingScreen.h"  // bannerEdgeColor (y windows.h por PlatformWindow.h)

#include <objidl.h>
#include <shellapi.h>
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace cramion::editor {

#if defined(_WIN32)
namespace {

constexpr wchar_t kClassName[] = L"CramionSplashWindow";
constexpr UINT kCloseMessage = WM_APP + 1;
constexpr UINT_PTR kTimer = 1;

std::wstring widenUtf8(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

// PPP del monitor (Windows 8.1+: GetDpiForMonitor; si no, la del sistema).
UINT monitorDpi(HMONITOR monitor) {
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const auto fn = [] {
        HMODULE shcore = LoadLibraryW(L"shcore.dll");
        return shcore != nullptr ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor")) : nullptr;
    }();
    UINT x = 96, y = 96;
    if (fn != nullptr && monitor != nullptr && SUCCEEDED(fn(monitor, 0 /*MDT_EFFECTIVE_DPI*/, &x, &y))) return x;
    HDC screen = GetDC(nullptr);
    const int dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96u;
}

// Esquinas redondeadas de Windows 11 (DWMWA_WINDOW_CORNER_PREFERENCE =
// DWMWCP_ROUND); en Windows 10 no hace nada. dwmapi se carga al vuelo.
void roundCorners(HWND hwnd) {
    using SetAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static const auto fn = [] {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        return dwm != nullptr ? reinterpret_cast<SetAttributeFn>(GetProcAddress(dwm, "DwmSetWindowAttribute")) : nullptr;
    }();
    if (fn == nullptr) return;
    const int round = 2;
    fn(hwnd, 33, &round, sizeof(round));
}

}  // namespace

struct SplashWindow::Impl {
    Config config;
    std::thread thread;

    // Compartido con el hilo principal.
    std::mutex mutex;
    std::condition_variable started_cv;
    bool started = false;
    float target = 0.0f;
    std::wstring status;
    std::atomic<HWND> hwnd{nullptr};
    std::atomic<bool> close_requested{false};
    std::atomic<bool> closing{false};  // close() antes de que la ventana existiera

    // Solo el hilo de la ventana.
    ULONG_PTR gdiplus = 0;
    std::unique_ptr<Gdiplus::Bitmap> image;
    std::array<unsigned char, 3> background{18, 20, 26};
    HICON icon_big = nullptr;
    HICON icon_small = nullptr;
    int width = 0;
    int height = 0;
    float scale = 1.0f;
    HDC base_dc = nullptr;
    HBITMAP base_bitmap = nullptr;
    HGDIOBJ base_old = nullptr;
    float shown = 0.0f;
    std::chrono::steady_clock::time_point opened{};
    std::chrono::steady_clock::time_point last_tick{};

    void run();
    void loadImage();
    void buildBase();
    void freeBase();
    void paint(HDC dc);
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
};

void SplashWindow::Impl::loadImage() {
    std::error_code error;
    if (config.image.empty() || !std::filesystem::is_regular_file(config.image, error)) return;
    image = std::make_unique<Gdiplus::Bitmap>(config.image.wstring().c_str());
    if (image->GetLastStatus() != Gdiplus::Ok || image->GetWidth() == 0 || image->GetHeight() == 0) {
        image.reset();
        return;
    }
    // El color del borde de la imagen: lo que no cubre (no deberia) y el fondo.
    const UINT iw = image->GetWidth();
    const UINT ih = image->GetHeight();
    Gdiplus::Rect all(0, 0, static_cast<INT>(iw), static_cast<INT>(ih));
    Gdiplus::BitmapData data{};
    if (image->LockBits(&all, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) == Gdiplus::Ok) {
        std::vector<unsigned char> rgba(static_cast<std::size_t>(iw) * ih * 4);
        for (UINT y = 0; y < ih; ++y) {
            const auto* row = static_cast<const unsigned char*>(data.Scan0) + static_cast<std::ptrdiff_t>(y) * data.Stride;
            unsigned char* out = rgba.data() + static_cast<std::size_t>(y) * iw * 4;
            for (UINT x = 0; x < iw; ++x) {
                out[x * 4 + 0] = row[x * 4 + 2];
                out[x * 4 + 1] = row[x * 4 + 1];
                out[x * 4 + 2] = row[x * 4 + 0];
                out[x * 4 + 3] = row[x * 4 + 3];
            }
        }
        image->UnlockBits(&data);
        background = bannerEdgeColor(rgba.data(), iw, ih);
    }
}

void SplashWindow::Impl::freeBase() {
    if (base_dc == nullptr) return;
    SelectObject(base_dc, base_old);
    DeleteObject(base_bitmap);
    DeleteDC(base_dc);
    base_dc = nullptr;
    base_bitmap = nullptr;
}

// Lo que no cambia: el banner escalado, el degradado de abajo y el titulo.
void SplashWindow::Impl::buildBase() {
    freeBase();
    if (width <= 0 || height <= 0) return;
    HDC screen = GetDC(nullptr);
    base_dc = CreateCompatibleDC(screen);
    base_bitmap = CreateCompatibleBitmap(screen, width, height);
    ReleaseDC(nullptr, screen);
    base_old = SelectObject(base_dc, base_bitmap);

    Gdiplus::Graphics g(base_dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(255, background[0], background[1], background[2]));
    const float w = static_cast<float>(width);
    const float h = static_cast<float>(height);
    if (image) {
        // La ventana tiene la proporcion de la imagen: la cubre entera.
        const auto iw = static_cast<Gdiplus::REAL>(image->GetWidth());
        const auto ih = static_cast<Gdiplus::REAL>(image->GetHeight());
        const float cover = std::max(w / iw, h / ih);
        const float dw = iw * cover;
        const float dh = ih * cover;
        Gdiplus::ImageAttributes attributes;
        attributes.SetWrapMode(Gdiplus::WrapModeTileFlipXY);  // sin el filo medio transparente al escalar
        g.DrawImage(image.get(), Gdiplus::RectF((w - dw) * 0.5f, (h - dh) * 0.5f, dw, dh), 0.0f, 0.0f, iw, ih,
                    Gdiplus::UnitPixel, &attributes);
    }
    // Degradado oscuro abajo: el texto se lee sobre cualquier banner.
    const float fade_top = h * 0.52f;
    Gdiplus::LinearGradientBrush fade(Gdiplus::PointF(0.0f, fade_top - 1.0f), Gdiplus::PointF(0.0f, h),
                                      Gdiplus::Color(0, 0, 0, 0), Gdiplus::Color(image ? 215 : 120, 0, 0, 0));
    g.FillRectangle(&fade, 0.0f, fade_top, w, h - fade_top);

    Gdiplus::FontFamily segoe(L"Segoe UI");
    const Gdiplus::FontFamily* family = segoe.IsAvailable() ? &segoe : Gdiplus::FontFamily::GenericSansSerif();
    const float margin = std::round(18.0f * scale);
    if (!image) {
        // Sin banner: el nombre del juego en grande, centrado.
        Gdiplus::Font big(family, std::round(30.0f * scale), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush ink(Gdiplus::Color(255, 236, 239, 245));
        Gdiplus::StringFormat center;
        center.SetAlignment(Gdiplus::StringAlignmentCenter);
        center.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        center.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        g.DrawString(config.title.c_str(), -1, &big, Gdiplus::RectF(margin, 0.0f, w - 2.0f * margin, h * 0.8f), &center, &ink);
    } else if (!config.title.empty()) {
        // Con banner: el nombre pequeno sobre la linea de estado.
        Gdiplus::Font name(family, std::round(15.0f * scale), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush ink(Gdiplus::Color(255, 240, 242, 247));
        Gdiplus::StringFormat left;
        left.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        left.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        const float y = h - std::round(64.0f * scale);
        g.DrawString(config.title.c_str(), -1, &name, Gdiplus::RectF(margin, y, w * 0.65f, std::round(22.0f * scale)), &left, &ink);
    }
    if (!config.detail.empty()) {
        // (No "small": es una macro de los headers de Windows.)
        Gdiplus::Font detail_font(family, std::round(11.0f * scale), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush ink(Gdiplus::Color(200, 205, 210, 220));
        Gdiplus::StringFormat right;
        right.SetAlignment(Gdiplus::StringAlignmentFar);
        right.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        const float y = h - std::round(62.0f * scale);
        g.DrawString(config.detail.c_str(), -1, &detail_font,
                     Gdiplus::RectF(w * 0.5f, y, w * 0.5f - margin, std::round(18.0f * scale)), &right, &ink);
    }
}

void SplashWindow::Impl::paint(HDC dc) {
    if (width <= 0 || height <= 0) return;
    if (base_dc == nullptr) buildBase();

    // La barra avanza suave hacia lo pedido (nunca hacia atras).
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - last_tick).count(), 0.0f, 0.25f);
    last_tick = now;
    float target_now = 0.0f;
    std::wstring status_now;
    {
        std::lock_guard lock(mutex);
        target_now = target;
        status_now = status;
    }
    shown += (target_now - shown) * (1.0f - std::exp(-dt * 6.0f));
    shown = std::clamp(shown, 0.0f, 1.0f);
    const float seconds = std::chrono::duration<float>(now - opened).count();

    HDC memory = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, width, height);
    HGDIOBJ old = SelectObject(memory, bitmap);
    BitBlt(memory, 0, 0, width, height, base_dc, 0, 0, SRCCOPY);
    {
        Gdiplus::Graphics g(memory);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        const float w = static_cast<float>(width);
        const float h = static_cast<float>(height);
        const float margin = std::round(18.0f * scale);
        const float bar_h = std::max(3.0f, std::round(4.0f * scale));
        const float bar_y = h - bar_h;

        // Barra: fondo, lo hecho y un brillo que la recorre (se ve viva aunque
        // un paso tarde: el hilo de la ventana no espera al del juego).
        Gdiplus::SolidBrush track(Gdiplus::Color(255, 34, 37, 46));
        g.FillRectangle(&track, 0.0f, bar_y, w, bar_h);
        const float filled = std::max(w * shown, bar_h * 2.0f);
        Gdiplus::SolidBrush fill(Gdiplus::Color(255, 58, 150, 255));
        g.FillRectangle(&fill, 0.0f, bar_y, filled, bar_h);
        const float sheen_w = std::round(140.0f * scale);
        const float period = 1.8f;
        const float travel = filled + sheen_w;
        const float sheen_x = std::fmod(seconds, period) / period * travel - sheen_w;
        Gdiplus::LinearGradientBrush sheen(Gdiplus::PointF(sheen_x, 0.0f), Gdiplus::PointF(sheen_x + sheen_w, 0.0f),
                                           Gdiplus::Color(0, 255, 255, 255), Gdiplus::Color(0, 255, 255, 255));
        const Gdiplus::Color colors[3] = {Gdiplus::Color(0, 255, 255, 255), Gdiplus::Color(150, 200, 230, 255),
                                          Gdiplus::Color(0, 255, 255, 255)};
        const Gdiplus::REAL positions[3] = {0.0f, 0.5f, 1.0f};
        sheen.SetInterpolationColors(colors, positions, 3);
        g.SetClip(Gdiplus::RectF(0.0f, bar_y, filled, bar_h));
        g.FillRectangle(&sheen, sheen_x, bar_y, sheen_w, bar_h);
        g.ResetClip();

        // Lo que se esta haciendo y el porcentaje.
        Gdiplus::FontFamily segoe(L"Segoe UI");
        const Gdiplus::FontFamily* family = segoe.IsAvailable() ? &segoe : Gdiplus::FontFamily::GenericSansSerif();
        Gdiplus::Font font(family, std::round(12.0f * scale), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        const float text_h = std::round(18.0f * scale);
        const float text_y = bar_y - std::round(10.0f * scale) - text_h;
        Gdiplus::StringFormat left;
        left.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        left.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::SolidBrush ink(Gdiplus::Color(235, 214, 219, 228));
        g.DrawString(status_now.c_str(), -1, &font, Gdiplus::RectF(margin, text_y, w * 0.78f - margin, text_h), &left, &ink);
        wchar_t percent[16];
        std::swprintf(percent, 16, L"%d %%", static_cast<int>(shown * 100.0f + 0.5f));
        Gdiplus::StringFormat right;
        right.SetAlignment(Gdiplus::StringAlignmentFar);
        right.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        Gdiplus::SolidBrush soft(Gdiplus::Color(220, 168, 176, 192));
        g.DrawString(percent, -1, &font, Gdiplus::RectF(w * 0.78f, text_y, w * 0.22f - margin, text_h), &right, &soft);
    }
    BitBlt(dc, 0, 0, width, height, memory, 0, 0, SRCCOPY);
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

LRESULT CALLBACK SplashWindow::Impl::proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) return DefWindowProcW(hwnd, msg, wparam, lparam);
    switch (msg) {
        case WM_TIMER:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            self->paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_PRINTCLIENT:
            // PrintWindow (capturas, lectores de pantalla): lo mismo en su DC.
            self->paint(reinterpret_cast<HDC>(wparam));
            return 0;
        case WM_NCHITTEST:
            return HTCAPTION;  // se puede arrastrar
        case WM_NCLBUTTONDBLCLK:
        case WM_NCRBUTTONUP:
            return 0;  // ni maximizar con doble clic ni menu de la ventana
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(nullptr, IDC_APPSTARTING));
            return TRUE;
        case WM_SIZE:
            self->width = LOWORD(lparam);
            self->height = HIWORD(lparam);
            self->freeBase();
            return 0;
        case WM_DPICHANGED: {
            self->scale = static_cast<float>(HIWORD(wparam)) / 96.0f;
            const RECT* r = reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            self->freeBase();
            return 0;
        }
        case WM_CLOSE:
            // Alt+F4 o "Cerrar ventana" en la barra de tareas: lo decide el juego.
            self->close_requested = true;
            return 0;
        case kCloseMessage:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kTimer);
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void SplashWindow::Impl::run() {
    // PPP por monitor en ESTE hilo (ImGui solo lo pone en el principal, con
    // SetThreadDpiAwarenessContext): si no, Windows la escala y se ve borrosa.
    {
        using SetContextFn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
        if (HMODULE user32 = GetModuleHandleW(L"user32.dll"); user32 != nullptr) {
            if (const auto fn = reinterpret_cast<SetContextFn>(GetProcAddress(user32, "SetThreadDpiAwarenessContext"))) {
                fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            }
        }
    }
    const auto signal_started = [this](HWND window) {
        hwnd = window;
        {
            std::lock_guard lock(mutex);
            started = true;
        }
        started_cv.notify_all();
    };
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr) != Gdiplus::Ok) {
        gdiplus = 0;
        signal_started(nullptr);
        return;
    }
    loadImage();

    HINSTANCE instance = GetModuleHandleW(nullptr);
    {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        ExtractIconExW(exe, 0, &icon_big, &icon_small, 1);
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = &Impl::proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_APPSTARTING);
    wc.hIcon = icon_big;
    wc.hIconSm = icon_small;
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);  // falla si ya existe (otra vez en el mismo proceso): vale igual

    // Tamano: ~38 % del ancho del monitor principal, con la proporcion del
    // banner (sin el, 16:7), sin pasar del 60 % del alto.
    HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work{0, 0, 1920, 1080};
    if (GetMonitorInfoW(monitor, &mi)) work = mi.rcWork;
    scale = static_cast<float>(monitorDpi(monitor)) / 96.0f;
    const float work_w = static_cast<float>(work.right - work.left);
    const float work_h = static_cast<float>(work.bottom - work.top);
    const float aspect = image ? static_cast<float>(image->GetHeight()) / static_cast<float>(image->GetWidth()) : 7.0f / 16.0f;
    float w = std::clamp(work_w * 0.38f, std::min(520.0f * scale, work_w * 0.9f), 1040.0f * scale);
    float h = w * aspect;
    if (h > work_h * 0.6f) {
        h = work_h * 0.6f;
        w = h / aspect;
    }
    width = static_cast<int>(std::lround(w));
    height = static_cast<int>(std::lround(h));
    const int x = work.left + (static_cast<int>(work_w) - width) / 2;
    const int y = work.top + (static_cast<int>(work_h) - height) / 2;

    DWORD ex_style = WS_EX_APPWINDOW;
    if (!config.activate) ex_style |= WS_EX_NOACTIVATE;
    HWND window = CreateWindowExW(ex_style, kClassName, config.title.empty() ? L"Cramion" : config.title.c_str(), WS_POPUP, x,
                                  y, width, height, nullptr, nullptr, instance, this);
    if (window == nullptr) {
        signal_started(nullptr);
        Gdiplus::GdiplusShutdown(gdiplus);
        return;
    }
    if (icon_big != nullptr) SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big));
    if (icon_small != nullptr) SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_small));
    roundCorners(window);
    opened = std::chrono::steady_clock::now();
    last_tick = opened;
    SetTimer(window, kTimer, 15, nullptr);
    ShowWindow(window, config.activate ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (config.activate) SetForegroundWindow(window);
    UpdateWindow(window);
    signal_started(window);
    if (closing.load()) DestroyWindow(window);  // close() llego mientras se abria

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    hwnd = nullptr;
    freeBase();
    image.reset();
    if (icon_big != nullptr) DestroyIcon(icon_big);
    if (icon_small != nullptr) DestroyIcon(icon_small);
    Gdiplus::GdiplusShutdown(gdiplus);
}

SplashWindow::SplashWindow() : impl_(std::make_unique<Impl>()) {}

SplashWindow::~SplashWindow() { close(); }

bool SplashWindow::available() { return true; }

bool SplashWindow::open(const Config& config) {
    if (impl_->thread.joinable()) return isOpen();
    impl_->config = config;
    impl_->thread = std::thread([impl = impl_.get()] { impl->run(); });
    {
        std::unique_lock lock(impl_->mutex);
        impl_->started_cv.wait_for(lock, std::chrono::seconds(2), [&] { return impl_->started; });
    }
    if (impl_->hwnd.load() == nullptr) {
        close();
        return false;
    }
    return true;
}

bool SplashWindow::isOpen() const { return impl_->hwnd.load() != nullptr; }

void SplashWindow::setProgress(float fraction, const std::string& status) {
    std::wstring text = widenUtf8(status);
    std::lock_guard lock(impl_->mutex);
    impl_->target = std::max(impl_->target, std::clamp(fraction, 0.0f, 1.0f));
    impl_->status = std::move(text);
}

bool SplashWindow::closeRequested() const { return impl_->close_requested.load(); }

void SplashWindow::keepOnTop() {
    if (HWND h = impl_->hwnd.load(); h != nullptr) {
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void SplashWindow::close() {
    if (!impl_ || !impl_->thread.joinable()) return;
    impl_->closing = true;  // antes de mirar hwnd (run() lo pone antes de mirar closing)
    if (HWND h = impl_->hwnd.load(); h != nullptr) PostMessageW(h, kCloseMessage, 0, 0);
    impl_->thread.join();
}

#else  // Android y Linux: sin ventana aparte (el banner lo pinta el juego)

struct SplashWindow::Impl {};

SplashWindow::SplashWindow() = default;
SplashWindow::~SplashWindow() = default;
bool SplashWindow::available() { return false; }
bool SplashWindow::open(const Config&) { return false; }
bool SplashWindow::isOpen() const { return false; }
void SplashWindow::setProgress(float, const std::string&) {}
bool SplashWindow::closeRequested() const { return false; }
void SplashWindow::keepOnTop() {}
void SplashWindow::close() {}

#endif

}  // namespace cramion::editor
