// Conduccion.cpp: teclado, mando o tactil -> el Vehicle del coche. Tambien el
// paseo automatico (P, ver Camara.cpp), el cambio de marchas, la vuelta a la
// carretera (R) y lo que se mueve con la direccion: pinzas de freno y volante.
#include "Comun.h"

using namespace cramion;
using coche::estado;
using coche::Vista;

class Conduccion : public Script {
public:
    Property<Entity> trazado{this, "trazado", {}, Requires("Spline"), Tooltip("El eje de la carretera")};
    Property<float> giro_maximo{this, "giro_maximo", 34.0f, Range(10, 45), Tooltip("Grados: el de los Wheel Collider de delante")};
    Property<float> carga{this, "carga_aerodinamica", 2.4f, Range(0, 8), Tooltip("N por (m/s)2: pega el coche al suelo al correr")};
    Property<float> resistencia{this, "resistencia_aire", 0.42f, Range(0, 3), Tooltip("N por (m/s)2")};
    Property<float> carril{this, "carril", 1.8f, Range(-4, 4), Tooltip("Metros a la derecha del eje")};
    Property<float> crucero{this, "crucero", 105.0f, Range(30, 250), Tooltip("Paseo automatico: km/h en recta")};

    void start() override {
        const char* sitios[4] = {"DI", "DD", "TI", "TD"};
        for (int i = 0; i < 4; ++i) {
            ruedas_[i] = entity().find(std::string("Rueda ") + sitios[i]);
            manguetas_[i] = entity().find(std::string("Mangueta ") + sitios[i]);
        }
        volante_ = entity().find("Volante");
        via_.medir(trazado);
        // Las vueltas del motor por cada m/s en cada marcha (las relaciones son
        // las del Vehicle).
        const float vuelta = entity().getFloat("Vehicle", "final_drive") * 60.0f / (2.0f * Mathf::pi * coche::kRadioDetras);
        const int marchas = entity().vehicleState()["gearCount"].asInt();
        for (int i = 0; i < marchas; ++i) {
            por_metro_.push_back(entity().getFloat("Vehicle", "gears[" + std::to_string(i) + "].ratio") * vuelta);
        }
    }

    void update(float dt) override {
        const Value v = entity().vehicleState();
        if (v.isNil()) return;
        const float avance = v["forwardSpeed"].asFloat() / 3.6f;  // m/s, negativo marcha atras
        estado.velocidad = v["speed"].asFloat();
        estado.vueltas = v["rpm"].asFloat();
        estado.fraccion = v["rpmFraction"].asFloat();
        if (estado.vista == Vista::Foto) return;  // el tiempo esta parado

        if (Input::keyDown("r") || entity().position().y < -3.0f) volverALaCarretera();

        // Con el paseo puesto, tocar un mando devuelve el volante.
        Mandos m;
        leerMandos(avance, m);
        if (estado.paseo && (m.gas > 0.2f || m.freno > 0.2f || std::fabs(m.giro) > 0.2f)) estado.paseo = false;
        if (estado.paseo) pilotar(avance, m);
        aplicar(avance, m, dt);
        cambiar(avance, m, dt);
    }

    void fixedUpdate(float) override {
        const Vec3 v = entity().velocity();
        const float rapidez = v.length();
        if (rapidez < 4.0f) return;
        entity().addForce(v * (-resistencia * rapidez) - entity().up() * (carga * rapidez * rapidez));
    }

    // La rueda visible gira entera (la mueve el Vehicle); la pinza sigue su
    // altura y su direccion, pero no rueda con ella.
    void lateUpdate(float) override {
        const float grados = giro_pedido_ * giro_maximo;
        for (int i = 0; i < 4; ++i) {
            manguetas_[i].setLocalPosition(ruedas_[i].localPosition());
            if (i < 2) manguetas_[i].setRotation(Vec3{0.0f, -grados, 0.0f});
        }
        volante_.setQuaternion(Quat::angleAxis(-grados * 4.0f, Vec3{0.0f, 0.338f, 0.941f}));
    }

private:
    struct Mandos {
        float gas = 0.0f, freno = 0.0f, giro = 0.0f, mano = 0.0f;
        bool atras = false;
    };

    static constexpr float kBatalla = 2.46f;  // metros entre ejes
    // Control de salida: en las marchas cortas sobra par para lo que agarran las
    // ruedas de atras. Cuanto acelerador admite cada una.
    static constexpr float kGasUtil[3] = {0.65f, 0.90f, 1.0f};

    Entity ruedas_[4], manguetas_[4], volante_;
    coche::Trazado via_;
    float gas_ = 0.0f, freno_ = 0.0f, giro_ = 0.0f, giro_pedido_ = 0.0f;
    std::vector<float> por_metro_;
    int marcha_ = 1;               // con la que empieza el Vehicle en manual
    float animo_ = 0.0f;           // 0 = paseando, 1 = a fondo
    float espera_ = 0.0f, corte_ = 0.0f, a_mano_ = 0.0f;

    void leerMandos(float avance, Mandos& m) {
        const float eje = Input::axis("Vertical");
        const float adelante = Mathf::max(eje, Input::getGamepadAxis("rt").asFloat());
        const float atras = Mathf::max(-eje, Input::getGamepadAxis("lt").asFloat());
        m.giro = Mathf::clamp(Input::axis("Horizontal"), -1.0f, 1.0f);
        m.mano = Input::key("Space") || Input::getGamepadButton("b").asBool() ? 1.0f : 0.0f;
        // Pedir lo contrario de lo que hace el coche es frenar.
        if (avance > 0.8f) {
            m.gas = adelante;
            m.freno = atras;
        } else if (avance < -0.8f) {
            m.gas = atras;
            m.atras = true;
            m.freno = adelante;
        } else {
            m.atras = atras > adelante;
            m.gas = Mathf::max(adelante, atras);
        }
    }

    void aplicar(float avance, const Mandos& m, float dt) {
        // El teclado es todo o nada: estos ritmos son los de un pie y unas manos.
        gas_ = Mathf::moveTowards(gas_, m.gas, dt * (m.gas > gas_ ? 4.0f : 8.0f));
        freno_ = Mathf::moveTowards(freno_, m.freno, dt * (m.freno > freno_ ? 5.0f : 10.0f));
        const bool soltando = std::fabs(m.giro) < std::fabs(giro_);
        const float manos = estado.paseo ? 6.0f : (soltando ? 4.5f : 2.6f);
        giro_ = Mathf::moveTowards(giro_, m.giro, dt * manos);
        // Cuanto mas rapido, menos se gira: lo que el neumatico aguanta
        // (unos 12.5 m/s2 de lado) y algo mas para poder sacarlo de sitio.
        const float v2 = Mathf::max(avance * avance, 1.0f);
        const float util = std::atan(kBatalla * 12.5f / v2) * Mathf::rad2deg + 3.5f;
        giro_pedido_ = giro_ * (estado.paseo ? 1.0f : Mathf::min(1.0f, util / giro_maximo));

        // Parado y sin pedir nada, el freno de mano: las cuestas no lo mueven.
        const bool quieto = std::fabs(avance) < 0.6f && gas_ < 0.02f;
        float gas = gas_ * (marcha_ >= 1 && marcha_ <= 3 ? kGasUtil[marcha_ - 1] : m.atras ? 0.45f : 1.0f);
        if (corte_ > 0.0f) gas = 0.0f;  // al cambiar, el motor suelta un instante
        entity().setVehicleInput(m.atras ? -gas : gas, giro_pedido_, freno_, quieto ? 1.0f : m.mano);
        estado.acelerador = gas_;
        estado.freno = Mathf::max(freno_, m.mano);
        estado.marcha_atras = m.atras && gas_ > 0.02f;
    }

    // --- Cambio -------------------------------------------------------------------------
    // El Vehicle va en manual y la marcha se decide aqui, como un doble embrague:
    // paseando sube pronto, a fondo estira hasta el corte y al pisar baja de
    // golpe las que hagan falta. Con las levas (Q y E, o LB y RB) manda el
    // conductor; a los seis segundos de no tocarlas vuelve a automatico.
    float vueltasEn(int marcha, float avance) const { return por_metro_[static_cast<std::size_t>(marcha - 1)] * avance; }
    void cambiar(float avance, const Mandos& m, float dt) {
        if (por_metro_.empty()) return;
        const int ultima = static_cast<int>(por_metro_.size());
        espera_ -= dt;
        corte_ -= dt;
        a_mano_ -= dt;
        const float pide = Mathf::max(m.gas, m.freno > 0.3f ? 0.6f : 0.0f);
        animo_ = Mathf::moveTowards(animo_, pide, dt * (pide > animo_ ? 4.0f : 0.30f));

        int quiere = marcha_;
        if (std::fabs(avance) < 0.8f) {
            quiere = m.atras ? -1 : gas_ > 0.01f ? 1 : 0;
        } else if (avance < 0.0f) {
            quiere = -1;
        } else if (marcha_ < 1) {
            quiere = 1;
        } else {
            const int leva = (Input::keyDown("e") || Input::getGamepadButtonDown("rb").asBool() ? 1 : 0) -
                             (Input::keyDown("q") || Input::getGamepadButtonDown("lb").asBool() ? 1 : 0);
            if (leva != 0) {
                a_mano_ = 6.0f;
                const int otra = Mathf::clamp(marcha_ + leva, 1, ultima);
                if (vueltasEn(otra, avance) < 8700.0f) quiere = otra;  // no deja pasarse de vueltas
            } else if (a_mano_ <= 0.0f && espera_ <= 0.0f) {
                const float sube = Mathf::lerp(2700.0f, 8200.0f, animo_), baja = Mathf::lerp(2100.0f, 6600.0f, animo_);
                // Con las ruedas patinando el motor llega antes al corte que el coche.
                const float ahora = vueltasEn(marcha_, avance);
                if (marcha_ < ultima && (ahora >= sube || (estado.vueltas > 8450.0f && ahora > sube * 0.85f))) quiere = marcha_ + 1;
                else while (quiere > 1 && vueltasEn(quiere - 1, avance) < baja) --quiere;
            }
        }
        if (quiere == marcha_) return;
        entity().shiftGear(quiere - marcha_);
        if (quiere > marcha_ && marcha_ >= 1) corte_ = 0.07f;
        espera_ = 0.40f;
        marcha_ = quiere;
        estado.marcha = quiere;
    }

    // --- Paseo automatico -------------------------------------------------------------

    // La velocidad (m/s) con la que se llega bien a todo lo que viene.
    float velocidadSegura(int i) const {
        constexpr float kPaso = coche::Trazado::kPaso;
        float v2 = std::pow(crucero / 3.6f, 2.0f);
        for (int k = 0; k < 26; ++k) {
            const Vec3 a = via_.punto(i + k) - via_.punto(i + k - 3), b = via_.punto(i + k + 3) - via_.punto(i + k);
            const float angulo = std::acos(Mathf::clamp(Vec3::dot(a.normalized(), b.normalized()), -1.0f, 1.0f));
            const float curvatura = angulo / (3.0f * kPaso);
            // 4.6 m/s2 de lado en la curva y 3.5 m/s2 al frenar antes de ella.
            v2 = Mathf::min(v2, 4.6f / Mathf::max(curvatura, 1e-4f) + 2.0f * 3.5f * static_cast<float>(k) * kPaso);
        }
        return std::sqrt(v2);
    }
    void pilotar(float avance, Mandos& m) {
        if (via_.vacio()) return;
        const Vec3 aqui = entity().position();
        const int i = via_.masCerca(aqui);
        // Persecucion pura: el arco que pasa por un punto del carril.
        const Vec3 d = via_.al(i, 6.0f + std::fabs(avance) * 0.55f, carril) - aqui;
        const float lado = Vec3::dot(d, entity().right());
        m.giro = Mathf::clamp(std::atan2(2.0f * kBatalla * lado, d.sqrLength()) * Mathf::rad2deg / giro_maximo, -1.0f, 1.0f);
        const float falta = velocidadSegura(i) - avance;
        m.gas = Mathf::clamp(falta * 0.22f + 0.10f, 0.0f, 0.75f);
        m.freno = falta < -1.2f ? Mathf::clamp(-falta * 0.10f, 0.0f, 0.7f) : 0.0f;
        if (m.freno > 0.0f) m.gas = 0.0f;
    }

    void volverALaCarretera() {
        if (via_.vacio()) return;
        const int i = via_.masCerca(entity().position());
        const Vec3 rumbo = via_.rumbo(i);
        entity().setPosition(via_.al(i, 0.0f, carril) + Vec3{0.0f, 0.12f, 0.0f});
        entity().setRotation(Vec3{0.0f, std::atan2(-rumbo.x, -rumbo.z) * Mathf::rad2deg, 0.0f});
        entity().setVelocity(Vec3{});
        entity().setAngularVelocity(Vec3{});
        gas_ = freno_ = giro_ = animo_ = 0.0f;
    }
};

CRAMION_SCRIPT(Conduccion)
