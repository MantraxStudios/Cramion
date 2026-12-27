// Lo que comparten los scripts del juego: capas, superficies, balas y quien es
// quien en la partida (el jugador, los enemigos vivos, las coberturas...).
//
// Todos los scripts del proyecto acaban en la misma DLL, asi que `mundo` es uno
// solo: cada script se apunta en su awake() y se borra en su onDestroy(), y los
// demas lo usan por su interfaz (Protagonista, Marcador, Arbitro...) sin saber
// de que clase es. Por eso el juego en primera y en tercera persona comparten
// los enemigos, la interfaz y la partida.
#pragma once

#include <cramion/Script.h>

#include <functional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace juego {

using namespace cramion;

// --- Capas (Project Settings > Physics) ---------------------------------------
enum Capa { kIgnorar = 2, kJugador = 6, kEnemigos = 7, kArma = 8, kCristales = 9, kSueltos = 10, kCaidos = 11 };
constexpr std::uint32_t capa(int i) { return 1u << i; }
constexpr std::uint32_t kDecorado = capa(kIgnorar) | capa(kArma) | capa(kSueltos) | capa(kCaidos);
// Lo que para la vista, la camara y los pasos: el mundo sin cristales ni personajes.
constexpr std::uint32_t kPared = ~(kDecorado | capa(kJugador) | capa(kEnemigos) | capa(kCristales));
constexpr std::uint32_t kSolido = ~(kDecorado | capa(kJugador) | capa(kEnemigos));

// --- Azar -----------------------------------------------------------------------
inline std::mt19937& motorAzar() {
    static std::mt19937 m{0x4e617665u};
    return m;
}
inline float azar(float a, float b) { return std::uniform_real_distribution<float>(a, b)(motorAzar()); }
inline int azarEntero(int n) { return n > 1 ? static_cast<int>(motorAzar()() % static_cast<unsigned>(n)) : 0; }

// Una direccion al azar dentro de un cono de `grados` (mas densa en el centro).
inline Vec3 enCono(const Vec3& direccion, float grados) {
    const float r = std::tan(grados * Mathf::deg2rad) * std::pow(azar(0.0f, 1.0f), 0.7f);
    const float a = azar(0.0f, Mathf::tau);
    const Vec3 lado = Vec3::cross(direccion, std::fabs(direccion.y) > 0.95f ? Vec3::right() : Vec3::up()).normalized();
    const Vec3 alto = Vec3::cross(lado, direccion);
    return (direccion + (lado * std::cos(a) + alto * std::sin(a)) * r).normalized();
}

// De 0 a 1 entre a y b, con entrada y salida suaves (como el smoothstep de los
// shaders: Mathf::smoothstep, como en Unity, interpola de a a b).
inline float escalon(float a, float b, float x) {
    const float t = Mathf::clamp01((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}
// Acerca un valor a otro a ritmo constante de "cuanto queda" (igual a cualquier FPS).
inline float hacia(float a, float b, float ritmo, float dt) { return b + (a - b) * std::exp(-ritmo * dt); }
inline Vec3 hacia(const Vec3& a, const Vec3& b, float ritmo, float dt) { return b + (a - b) * std::exp(-ritmo * dt); }

// Un muelle amortiguado: retroceso, golpes de camara, inercia del arma.
struct Muelle {
    Vec3 valor{}, velocidad{};
    float dureza = 180.0f, freno = 20.0f;
    void avanza(float dt, const Vec3& meta = {}) {
        for (float queda = std::min(dt, 0.1f); queda > 0.0f; queda -= 1.0f / 240.0f) {
            const float paso = std::min(queda, 1.0f / 240.0f);
            velocidad += ((meta - valor) * dureza - velocidad * freno) * paso;
            valor += velocidad * paso;
        }
    }
    void empuja(const Vec3& v) { velocidad += v; }
};

// --- Sonido ---------------------------------------------------------------------
// Assets/Sonidos/<nombre>_<1..variantes>.ogg, sin repetir la ultima.
inline std::string variante(const char* nombre, int variantes) {
    static std::unordered_map<std::string, int> ultima;
    int k = 1 + azarEntero(variantes);
    int& antes = ultima[nombre];
    if (k == antes && variantes > 1) k = 1 + k % variantes;
    antes = k;
    return std::string("Sonidos/") + nombre + (variantes > 0 ? "_" + std::to_string(k) : std::string()) + ".ogg";
}
inline void suena(const char* nombre, int variantes, const Vec3& donde, float volumen, const char* bus = "Efectos") {
    Audio::playOneShot(variante(nombre, variantes), donde, volumen, bus);
}
// En la cabeza del jugador (sin posicion).
inline void suena(const char* nombre, int variantes, float volumen, const char* bus = "Efectos") {
    Audio::playOneShot(variante(nombre, variantes), Value(), volumen, bus);
}

// --- Superficies -----------------------------------------------------------------
// La etiqueta (Tag) de cada objeto del nivel dice de que esta hecho: decide el
// polvo, la marca de la bala, el sonido del impacto y el de los pasos.
enum class Superficie { Hormigon, Metal, Madera, Tierra, Cristal, Plastico, Goma, Carne };
struct FichaSuperficie {
    const char* etiqueta;
    Vec3 polvo;           // color
    float cuanto_polvo;   // 0..1
    int chispas;
    Vec3 trozo;           // color de las esquirlas
    const char* marca;    // Texturas/Calcos/bala_<marca>.png
    float marca_cm;
    const char* impacto;
    int impactos;
    const char* paso;
    int pasos;
};
inline const FichaSuperficie& ficha(Superficie s) {
    static const FichaSuperficie fichas[] = {
        {"Hormigon", {0.66f, 0.63f, 0.58f}, 1.0f, 0, {0.50f, 0.48f, 0.44f}, "hormigon", 9.0f, "imp_hormigon", 4, "paso_hormigon", 6},
        {"Metal", {0.42f, 0.41f, 0.40f}, 0.25f, 1, {0.35f, 0.34f, 0.33f}, "metal", 5.0f, "imp_metal", 4, "paso_metal", 4},
        {"Madera", {0.58f, 0.46f, 0.32f}, 0.6f, 0, {0.52f, 0.38f, 0.22f}, "madera", 7.0f, "imp_madera", 3, "paso_madera", 4},
        {"Tierra", {0.42f, 0.34f, 0.25f}, 1.0f, 0, {0.30f, 0.23f, 0.16f}, "tierra", 10.0f, "imp_tierra", 3, "paso_tierra", 6},
        {"Cristal", {0.80f, 0.84f, 0.86f}, 0.2f, 0, {0.85f, 0.92f, 0.95f}, "cristal", 16.0f, "imp_cristal", 3, "paso_hormigon", 6},
        {"Plastico", {0.60f, 0.60f, 0.62f}, 0.3f, 0, {0.45f, 0.45f, 0.48f}, "goma", 5.0f, "imp_madera", 3, "paso_madera", 4},
        {"Goma", {0.16f, 0.16f, 0.16f}, 0.3f, 0, {0.08f, 0.08f, 0.08f}, "goma", 5.0f, "imp_tierra", 3, "paso_madera", 4},
        {"Carne", {0.35f, 0.04f, 0.03f}, 0.0f, 0, {0.30f, 0.03f, 0.02f}, "", 0.0f, "imp_carne", 3, "paso_hormigon", 6},
    };
    return fichas[static_cast<int>(s)];
}

// --- Danos ------------------------------------------------------------------------
struct Golpe {
    float danio = 0.0f;
    Vec3 punto, direccion, normal;
    Vec3 origen;  // desde donde dispararon
    bool cabeza = false;
};
struct Respuesta {
    bool cabeza = false, muerto = false;
};
// A quien se le puede disparar (se apunta en mundo.blancos con su entidad).
class Blanco {
public:
    virtual ~Blanco() = default;
    virtual bool vivo() const = 0;
    virtual Vec3 cabeza() const = 0;
    virtual Respuesta recibe(const Golpe& golpe) = 0;
};

// --- Quien es quien -----------------------------------------------------------------
// Mandos del jugador en un frame (teclado, raton y mando ya juntos).
struct Mandos {
    Vec2 mover, mirar;  // -1..1 y grados
    bool correr = false, agachar = false, agachar_pulsa = false, saltar = false, voltereta = false;
    bool disparar = false, disparar_pulsa = false, apuntar = false;
    bool recargar = false, usar = false, usar_pulsa = false, modo = false, hombro = false, cubrirse = false;
    int arma = 0;       // 1, 2... = esa; -1 = la siguiente
};

class Protagonista : public Blanco {
public:
    virtual Vec3 pies() const = 0;
    virtual Vec3 pecho() const = 0;
    virtual Vec3 velocidad() const = 0;
    virtual float seOye() const = 0;       // metros a los que se le oye ahora
    virtual float seVe() const = 0;        // 1 = de pie; menos agachado o a cubierto
    virtual void pasaBala(const Vec3& desde, const Vec3& hasta) = 0;
    virtual bool cura(float cuanto) = 0;   // false: no le hacia falta
    virtual bool municion(int balas) = 0;  // 0 = llena la reserva
    virtual void controla(bool si) = 0;    // con false no obedece a los mandos
    virtual void ajustes() = 0;            // releer sensibilidad y demas
};

class Rival : public Blanco {
public:
    virtual Vec3 sitio() const = 0;
    virtual void avisa(const Vec3& donde, bool seguro) = 0;  // ruido, o un companero lo ha visto
};

class EfectosJuego {
public:
    virtual ~EfectosJuego() = default;
    virtual void impacto(Superficie s, const Vec3& punto, const Vec3& normal, const Vec3& direccion) = 0;
    virtual void sangre(const Vec3& punto, const Vec3& direccion, bool cabeza) = 0;
    virtual void charco(const Vec3& suelo) = 0;
    virtual void trazadora(const Vec3& desde, const Vec3& hasta) = 0;
    virtual void vaina(const Vec3& donde, const Vec3& velocidad, bool larga) = 0;
    virtual void humo(const Vec3& donde, const Vec3& velocidad, float tamano) = 0;
};

class Marcador {
public:
    virtual ~Marcador() = default;
    virtual void vida(float v) = 0;
    virtual void arma(const char* nombre, const char* icono, bool automatica) = 0;
    virtual void municion(int balas, int cargador, int reserva) = 0;
    virtual void mira(float apertura, float opacidad, bool tapada) = 0;  // unidades de la interfaz (1080 de alto)
    virtual void acierto(bool cabeza, bool muerto) = 0;
    virtual void herida(const Vec3& desde) = 0;
    virtual void sospecha(float cuanto, const Vec3& desde) = 0;          // un enemigo te esta descubriendo
    virtual void aviso(const std::string& tecla, const std::string& texto, float progreso) = 0;  // "" = quitarlo
    virtual void objetivo(const std::string& texto) = 0;
    virtual void marcas(const std::vector<Vec3>& sitios) = 0;
    virtual void cartel(const std::string& titulo, const std::string& texto, float segundos) = 0;
    virtual void ver(bool si) = 0;
    virtual void telon(float opacidad, float segundos) = 0;
};

class Arbitro {
public:
    virtual ~Arbitro() = default;
    virtual void muereJugador() = 0;
    virtual void cae(Rival* quien, bool cabeza) = 0;
    virtual void tiro(bool acerto) = 0;
    virtual bool jugando() const = 0;
};

// Sitio para cubrirse: `peligro` es la direccion de la que protege.
struct Puesto {
    Vec3 sitio, peligro;
    bool alto = false;          // alto: de pie, se asoma de lado; bajo: agachado, se asoma por encima
    const void* ocupa = nullptr;
};

// La camara de este frame (la pone el jugador): la usan la interfaz y los efectos.
struct Camara {
    Vec3 sitio, adelante{0, 0, -1}, derecha{1, 0, 0}, arriba{0, 1, 0};
    float fov = 75.0f;
};

struct Mundo {
    Protagonista* jugador = nullptr;
    EfectosJuego* efectos = nullptr;
    Marcador* marcador = nullptr;
    Arbitro* arbitro = nullptr;
    std::vector<Rival*> rivales;
    std::vector<Puesto*> puestos;
    std::unordered_map<std::uint64_t, Blanco*> blancos;
    std::unordered_map<std::uint64_t, Superficie> superficies;
    Camara camara;
    int asomados = 0;                      // enemigos disparando a la vez (se turnan)
    bool pausa = false;
    bool usa = false;                      // el jugador mantiene la tecla de usar
    std::function<void(Mandos&)> piloto;   // pruebas y demostraciones: juega solo
};
inline Mundo mundo;

inline Superficie superficieDe(const Entity& e) {
    const auto visto = mundo.superficies.find(e.id());
    if (visto != mundo.superficies.end()) return visto->second;
    Superficie s = Superficie::Hormigon;
    const std::string etiqueta = e.tag();
    for (int i = 0; i <= static_cast<int>(Superficie::Carne); ++i) {
        if (etiqueta == ficha(static_cast<Superficie>(i)).etiqueta) s = static_cast<Superficie>(i);
    }
    mundo.superficies[e.id()] = s;
    return s;
}

// --- Rayos y balas ---------------------------------------------------------------------
inline bool rayo(const Vec3& desde, const Vec3& direccion, float largo, RaycastHit* golpe, std::uint32_t capas) {
    return Physics::raycast(desde, direccion, largo, golpe, capas, Entity{}, Physics::QueryTriggers::Ignore);
}
// Se ve un punto desde otro.
inline bool despejado(const Vec3& a, const Vec3& b, std::uint32_t capas = kPared) {
    const Vec3 d = b - a;
    const float largo = d.length();
    return largo < 0.05f || !rayo(a, d / largo, largo - 0.03f, nullptr, capas);
}
// Distancia de un punto a la recta de la bala.
inline float distanciaARecta(const Vec3& p, const Vec3& origen, const Vec3& direccion) {
    return Vec3::cross(p - origen, direccion).length();
}

struct Bala {
    Vec3 origen, direccion;  // la cuenta: la camara del jugador o el arma del enemigo
    Vec3 boca;               // de donde se la ve salir
    float danio = 30.0f;
    float alcance = 160.0f;
    float pierde_desde = 30.0f, pierde_hasta = 80.0f;  // m: a partir de ahi hace la mitad
    bool del_jugador = false;
    bool trazadora = true;
};
// Dispara una bala: atraviesa los cristales, hiere a quien este en medio y deja
// su marca. Devuelve donde acabo y que hizo.
struct Tiro {
    Vec3 fin;
    bool dio = false, cabeza = false, muerto = false;
};
inline Tiro dispara(const Bala& b) {
    Tiro t;
    const std::uint32_t capas = ~(kDecorado | capa(b.del_jugador ? kJugador : kEnemigos));
    Vec3 desde = b.origen;
    float queda = b.alcance;
    t.fin = desde + b.direccion * queda;
    for (int cristales = 0; cristales < 4; ++cristales) {
        RaycastHit h;
        if (!rayo(desde, b.direccion, queda, &h, capas)) break;
        t.fin = h.point;
        const auto quien = mundo.blancos.find(h.entity.id());
        if (quien != mundo.blancos.end()) {
            Golpe g;
            const float lejos = Vec3::distance(b.origen, h.point);
            g.danio = b.danio * Mathf::lerp(1.0f, 0.5f, Mathf::inverseLerp(b.pierde_desde, b.pierde_hasta, lejos));
            g.punto = h.point;
            g.normal = h.normal;
            g.direccion = b.direccion;
            g.origen = b.boca;
            g.cabeza = distanciaARecta(quien->second->cabeza(), b.origen, b.direccion) < 0.17f;
            const Respuesta r = quien->second->recibe(g);
            t.dio = true;
            t.cabeza = r.cabeza;
            t.muerto = r.muerto;
            break;
        }
        const Superficie s = superficieDe(h.entity);
        if (mundo.efectos) mundo.efectos->impacto(s, h.point, h.normal, b.direccion);
        if (s != Superficie::Cristal) break;
        desde = h.point + b.direccion * 0.04f;
        queda -= h.distance + 0.04f;
    }
    if (mundo.efectos && b.trazadora) mundo.efectos->trazadora(b.boca, t.fin);
    if (!b.del_jugador && mundo.jugador && !t.dio) mundo.jugador->pasaBala(b.boca, t.fin);
    return t;
}

// El ruido de un disparo despierta a los que lo oyen.
inline void ruido(const Vec3& donde, float metros) {
    for (Rival* r : mundo.rivales) {
        if (Vec3::distance(r->sitio(), donde) < metros) r->avisa(donde, false);
    }
}

}  // namespace juego
