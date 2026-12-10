#ifndef CRAMION_EDITOR_SPLASH_WINDOW_H
#define CRAMION_EDITOR_SPLASH_WINDOW_H

// Ventana de arranque del juego exportado, como la de Unreal Engine: pequena,
// sin marco y centrada, con el banner del juego, su nombre, una barra de
// progreso y lo que se esta haciendo. Vive en SU PROPIO HILO: se pinta, se
// anima y atiende sus mensajes aunque el hilo principal este ocupado (crear
// Vulkan, compilar shaders, leer la escena, los primeros frames de los
// scripts), asi que Windows nunca la marca "No responde". La ventana del
// juego se crea oculta y aparece cuando todo esta listo; entonces esta se
// cierra (PlayerMain.cpp).
//
// Solo Windows. En Android y Linux available() es false: alli el banner y la
// barra los pinta el propio juego (y VulkanRenderer::setSplashImage mientras
// se crea el renderizador).

#include <filesystem>
#include <memory>
#include <string>

namespace cramion::editor {

class SplashWindow {
public:
    struct Config {
        std::filesystem::path image;  // banner (png/jpg); sin el, fondo oscuro con el titulo
        std::wstring title;           // nombre del juego: texto y barra de tareas
        std::wstring detail;          // texto pequeno (la version); opcional
        bool activate = true;         // false: aparece sin quitar el foco a nadie
    };

    SplashWindow();
    ~SplashWindow();  // close()
    SplashWindow(const SplashWindow&) = delete;
    SplashWindow& operator=(const SplashWindow&) = delete;

    static bool available();

    // Abre la ventana y espera (como mucho ~2 s) a que este en pantalla.
    // false si no se pudo: el juego sigue sin ella.
    bool open(const Config& config);
    bool isOpen() const;

    // Desde cualquier hilo. fraction 0..1 del arranque entero: la barra
    // avanza suave hacia ella y nunca retrocede. status en UTF-8.
    void setProgress(float fraction, const std::string& status);

    // El jugador la cerro (Alt+F4 o la barra de tareas): el juego debe salir.
    bool closeRequested() const;

    // Encima de todo mientras aparece la ventana del juego (que no la tape
    // a medio pintar); close() la quita.
    void keepOnTop();

    // Cierra la ventana y espera a su hilo. Se puede llamar varias veces.
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cramion::editor

#endif  // CRAMION_EDITOR_SPLASH_WINDOW_H
