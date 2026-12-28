// Estudio.cpp: la plataforma que gira y los montajes de luz. Cada montaje es un
// juego de materiales para la caja, el aro y el fondo: brillan de verdad, y lo que
// alumbra el coche y lo que refleja la pintura sale de ellos.
#include "Comun.h"

using namespace cramion;

class Estudio : public Script {
public:
    Property<Entity> coche{this, "coche"};
    Property<Entity> camara_{this, "camara"};
    Property<float> giro{this, "giro", 5.0f, Range(-40, 40), Tooltip("Grados por segundo")};
    Property<float> angulo{this, "angulo", 0.0f, Range(-180, 180), Tooltip("Como esta puesto el coche al empezar")};
    Property<bool> girando{this, "girando", true};
    Property<int> montaje{this, "montaje", 0, Options{"Estudio", "Contraluz", "Silueta"}};

    void start() override {
        plataforma_ = entity().find("Plataforma");
        caja_ = entity().find("CajaCenital");
        marco_ = entity().find("CajaCenitalMarco");
        aro_ = entity().find("Aro");
        // Sin trazado de rayos, una malla que brilla no alumbra: focos en su lugar.
        if (!Graphics::get("ray_tracing").asBool()) {
            for (int i = 1; i <= 4; ++i) {
                Scene::find("Sin rayos " + std::to_string(i)).setField("Light", "intensity", 34.0f);
            }
        }
        iluminar(montaje);
        on("OnGirar", [this](const Value&) { girando = !girando; });
        on("OnMontaje", [this](const Value&) { iluminar((montaje + 1) % 3); });
    }

    void update(float dt) override {
        // Los cristales reflejan una sonda: se hornea al empezar y con cada
        // montaje, cuando ya se ha dibujado con las luces nuevas.
        if (hornear_ > 0 && --hornear_ == 0) Graphics::bakeReflectionProbes();
        if (Input::keyDown("g")) girando = !girando;
        if (Input::keyDown("b")) iluminar((montaje + 1) % 3);
        ritmo_ = Mathf::moveTowards(ritmo_, girando ? 1.0f : 0.0f, dt * 0.8f);  // no arranca ni para de golpe
        angulo = Mathf::repeat(angulo + giro * ritmo_ * dt, 360.0f);
        const Vec3 g{0.0f, angulo, 0.0f};
        plataforma_.setRotation(g);
        if (coche.get()) coche.get().setRotation(g);
        // La caja del techo, siempre a lo largo del coche: deja una sola linea.
        caja_.setRotation(g);
        marco_.setRotation(g);
    }
    // El aro gira con la camara: las tiras de perfil y el contraluz quedan donde
    // las pondria el fotografo para ese encuadre.
    void lateUpdate(float) override {
        const Vec3 p = camara_.get().position();
        aro_.setRotation(Vec3{0.0f, -std::atan2(p.x, -p.z) * Mathf::rad2deg, 0.0f});
    }

    void iluminar(int cual) {
        montaje = cual;
        hornear_ = 4;
        static constexpr const char* kMaterial[3][3] = {{"LuzCenital", "LuzAro", "Fondo"},
                                                        {"LuzCenitalBaja", "LuzAroContraluz", "FondoClaro"},
                                                        {"LuzPerfil", "LuzAroSilueta", "FondoNegro"}};
        const auto poner = [&](const char* pieza, int m) {
            entity().find(pieza).asEntity().setMaterial(0, std::string("Materiales/") + kMaterial[cual][m] + ".crmat");
        };
        poner("CajaCenital", 0);
        poner("Aro", 1);
        poner("Fondo", 2);
    }

private:
    Entity plataforma_, caja_, marco_, aro_;
    float ritmo_ = 0.0f;
    int hornear_ = 0;
};

CRAMION_SCRIPT(Estudio)
