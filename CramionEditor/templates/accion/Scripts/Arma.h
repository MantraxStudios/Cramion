// Las armas: sus numeros (FichaArma) y su estado (balas, dispersion, recarga).
// Para ajustar un arma se cambian los numeros de fusil() o pistola(); los
// tiempos de la recarga son los de sus animaciones.
#pragma once

#include "Comun.h"

namespace juego {

struct FichaArma {
    const char* nombre;
    const char* icono;           // Interfaz/<icono>.png
    int cargador, reserva;
    float cadencia;              // disparos por minuto
    bool automatica;
    float danio;
    float pierde_desde, pierde_hasta;
    // Dispersion: medio angulo del cono (grados)
    float cono_cadera, cono_mira, cono_andando, cono_por_tiro, cono_maximo, cono_recupera;
    // Retroceso por disparo (grados) y cuanto empuja el arma
    float sube, lado, empuja;
    // Segundos de la recarga con bala en la recamara y vacia, y sus momentos
    float recarga, recarga_vacia, sale, entra, entra_vacia, cierra;
    float saca, guarda;
    // Sonidos
    const char* disparo;
    int disparos;
    const char* cierre;
    float oyen;                  // metros a los que se oye
};

inline const FichaArma& fusil() {
    static const FichaArma f{"FA-7", "arma_fusil", 30, 120, 690.0f, true, 34.0f, 35.0f, 90.0f,
                             1.9f, 0.10f, 1.1f, 0.24f, 3.4f, 7.5f,
                             0.62f, 0.30f, 1.0f,
                             2.30f, 2.87f, 0.56f, 1.58f, 1.58f, 2.02f, 0.63f, 0.33f,
                             "fusil", 4, "cerrojo", 55.0f};
    return f;
}
inline const FichaArma& pistola() {
    static const FichaArma f{"P9", "arma_pistola", 15, 60, 420.0f, false, 30.0f, 14.0f, 45.0f,
                             1.5f, 0.16f, 0.9f, 0.55f, 3.6f, 9.0f,
                             0.95f, 0.35f, 0.8f,
                             1.87f, 2.27f, 0.20f, 1.08f, 1.08f, 1.49f, 0.50f, 0.27f,
                             "pistola", 3, "corredera", 38.0f};
    return f;
}

enum class FaseArma { Lista, Recarga, Saca, Guarda };
enum class SucesoArma { Nada, SaleCargador, EntraCargador, Cierra, Termina };

struct Arma {
    const FichaArma* ficha = nullptr;
    int balas = 0, reserva = 0;
    FaseArma fase = FaseArma::Lista;
    float t = 0.0f;       // segundos en la fase
    float espera = 0.0f;  // hasta el siguiente disparo
    float cono = 0.0f;    // dispersion acumulada al disparar
    bool vacia = false;   // la recarga empezo sin balas
    bool automatica = true;

    void prepara(const FichaArma& f) {
        ficha = &f;
        balas = f.cargador;
        reserva = f.reserva;
        automatica = f.automatica;
    }
    float falta() const { return dura() - t; }  // segundos para acabar la fase
    bool puedeTirar() const { return fase == FaseArma::Lista && espera <= 0.0f && balas > 0; }
    bool puedeRecargar() const { return fase == FaseArma::Lista && balas < ficha->cargador && reserva > 0; }
    void gasta() {
        --balas;
        espera += 60.0f / ficha->cadencia;
        cono = std::min(cono + ficha->cono_por_tiro, ficha->cono_maximo);
    }
    void empieza(FaseArma f) {
        fase = f;
        t = 0.0f;
        if (f == FaseArma::Recarga) vacia = balas == 0;
    }
    float dura() const {
        switch (fase) {
            case FaseArma::Recarga: return vacia ? ficha->recarga_vacia : ficha->recarga;
            case FaseArma::Saca: return ficha->saca;
            case FaseArma::Guarda: return ficha->guarda;
            default: return 0.0f;
        }
    }
    // Avanza el tiempo; devuelve lo que ha pasado (como mucho una cosa por frame).
    SucesoArma avanza(float dt) {
        espera = std::max(espera - dt, fase == FaseArma::Lista ? -dt : 0.0f);
        if (espera < 0.0f) espera = 0.0f;
        cono = std::max(0.0f, cono - ficha->cono_recupera * dt);
        if (fase == FaseArma::Lista) return SucesoArma::Nada;
        const float antes = t;
        t += dt;
        const auto pasa = [&](float momento) { return antes < momento && t >= momento; };
        if (fase == FaseArma::Recarga) {
            const float entra = vacia ? ficha->entra_vacia : ficha->entra;
            if (pasa(ficha->sale)) return SucesoArma::SaleCargador;
            if (pasa(entra)) {
                const int faltan = std::min(ficha->cargador - balas, reserva);
                balas += faltan;
                reserva -= faltan;
                return SucesoArma::EntraCargador;
            }
            if (vacia && pasa(ficha->cierra)) return SucesoArma::Cierra;
        }
        if (t >= dura()) {
            fase = FaseArma::Lista;
            t = 0.0f;
            return SucesoArma::Termina;
        }
        return SucesoArma::Nada;
    }
    // Medio angulo del cono ahora mismo. apunta: 0 cadera, 1 mira; anda: 0..1.
    float dispersion(float apunta, float anda, bool agachado, bool en_el_aire) const {
        float c = Mathf::lerp(ficha->cono_cadera, ficha->cono_mira, apunta);
        c += ficha->cono_andando * anda * Mathf::lerp(1.0f, 0.25f, apunta);
        c += cono * Mathf::lerp(1.0f, 0.35f, apunta);
        if (en_el_aire) c += 2.5f;
        return agachado ? c * 0.75f : c;
    }
};

}  // namespace juego
