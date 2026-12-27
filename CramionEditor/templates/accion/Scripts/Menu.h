#pragma once

#include <string>

namespace juego {

// El menu de pausa y la pantalla del final (Menu.cpp).
class PantallaMenu {
public:
    virtual ~PantallaMenu() = default;
    virtual void pausa(bool si) = 0;
    virtual void fin(bool ganada, const std::string& titulo, const std::string& texto) = 0;
};
inline PantallaMenu* menu = nullptr;

}  // namespace juego
