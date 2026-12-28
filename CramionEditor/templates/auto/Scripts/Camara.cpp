// Camara.cpp: todas las camaras del coche.
//   Estudio      alrededor del coche, con el raton o el stick derecho
//   Persecucion  detras, con el peso de una camara de verdad
//   Capo, Interior, Rueda   fijas al coche (C cambia de una a otra)
//   Detalle      planos cortos, como un anuncio (V); con el paseo automatico
//                (P) ademas lo espera al borde de la carretera
//   Foto         alrededor, con el tiempo parado (F)
#include "Comun.h"

using namespace cramion;
using coche::estado;
using coche::Vista;

namespace {

// Un plano de detalle, en metros respecto al coche: x a su derecha, y arriba,
// z hacia atras. La camara va de `desde` a `hasta` mirando a `mira`.
struct Plano {
    Vec3 desde, hasta, mira_desde, mira_hasta;
    float milimetros, apertura, segundos;
    bool dentro = false;  // en la cabina
};
constexpr std::array<Plano, 8> kDetalles{{
    {{4.6f, 0.66f, -7.6f}, {3.3f, 0.72f, -8.3f}, {0.0f, 0.58f, -0.4f}, {0.0f, 0.58f, -0.5f}, 85.0f, 4.0f, 6.0f},   // de tres cuartos
    {{1.75f, 0.78f, -3.75f}, {1.20f, 0.74f, -3.95f}, {0.64f, 0.65f, -1.78f}, {0.60f, 0.65f, -1.80f}, 100.0f, 2.8f, 5.0f},  // faro
    {{-3.05f, 0.36f, -2.25f}, {-2.90f, 0.44f, -1.25f}, {-0.86f, 0.35f, -1.24f}, {-0.86f, 0.34f, -1.24f}, 90.0f, 2.8f, 5.0f},  // rueda
    {{4.6f, 0.60f, -2.6f}, {4.5f, 0.66f, 1.6f}, {0.85f, 0.62f, -1.0f}, {0.85f, 0.68f, 1.3f}, 75.0f, 2.8f, 7.0f},   // el costado
    {{-1.55f, 1.12f, -4.6f}, {0.30f, 1.08f, -4.8f}, {-0.05f, 0.78f, -1.5f}, {0.05f, 0.78f, -1.5f}, 80.0f, 4.0f, 5.0f},   // el capo
    {{0.10f, 1.05f, 0.42f}, {-0.06f, 1.08f, 0.24f}, {-0.30f, 0.80f, -0.9f}, {-0.30f, 0.82f, -0.9f}, 26.0f, 4.0f, 6.0f, true},  // el puesto
    {{-2.7f, 1.02f, 4.7f}, {-1.2f, 1.06f, 5.0f}, {-0.40f, 0.76f, 1.9f}, {-0.05f, 0.76f, 1.95f}, 90.0f, 2.8f, 6.0f},   // pilotos
    {{4.9f, 2.55f, -5.8f}, {3.2f, 2.95f, -6.6f}, {0.0f, 0.55f, -0.1f}, {0.0f, 0.55f, -0.2f}, 60.0f, 5.6f, 6.0f},   // desde arriba
}};
// Los del paseo: el coche en marcha visto desde otro coche o desde el aire.
constexpr std::array<Plano, 5> kEnMarcha{{
    {{-1.9f, 0.72f, -7.2f}, {-1.4f, 0.80f, -6.4f}, {0.0f, 0.50f, 0.0f}, {0.0f, 0.50f, 0.0f}, 50.0f, 4.0f, 7.0f},
    {{0.9f, 0.48f, 6.0f}, {-0.6f, 0.62f, 5.4f}, {0.0f, 0.72f, -2.0f}, {0.0f, 0.72f, -2.0f}, 35.0f, 5.6f, 6.0f},
    {{-1.85f, 0.50f, -3.1f}, {-1.80f, 0.55f, -2.9f}, {-0.90f, 0.42f, -1.3f}, {-0.90f, 0.42f, -1.3f}, 28.0f, 4.0f, 5.0f},
    {{-4.6f, 0.85f, -1.9f}, {-4.4f, 0.75f, 1.6f}, {0.0f, 0.58f, -0.3f}, {0.0f, 0.60f, 0.3f}, 40.0f, 4.0f, 7.0f},
    {{-7.0f, 8.5f, 13.0f}, {-9.0f, 11.0f, 9.0f}, {0.0f, 0.5f, -4.0f}, {0.0f, 0.5f, -5.0f}, 35.0f, 0.0f, 8.0f},
}};

}  // namespace

class Camara : public Script {
public:
    Property<Entity> coche{this, "coche"};
    Property<Entity> trazado{this, "trazado", {}, Tooltip("El eje de la carretera: donde se ponen las camaras del borde")};
    Property<bool> en_estudio{this, "en_estudio", false};
    Property<std::string> salir_a{this, "salir_a", std::string(), Tooltip("Escena a la que vuelve Escape")};

    void start() override {
        estado.vista = casa();
        estado.paseo = estado.en_cabina = false;
        Time::setTimeScale(1.0f);
        via_.medir(trazado);
        const Vec3 f = coche.get().forward();
        guinada_ = std::atan2(-f.x, -f.z) * Mathf::rad2deg;
        lente(en_estudio ? 85.0f : 28.0f, 0.0f, 0.0f);

        on("OnInterior", [this](const Value&) { ver(estado.vista == Vista::Interior ? casa() : Vista::Interior); });
        on("OnDetalle", [this](const Value&) { ver(estado.vista == Vista::Detalle ? casa() : Vista::Detalle); });
        on("OnPaseo", [this](const Value&) { pasear(!estado.paseo); });
        on("OnFoto", [this](const Value&) { estado.vista == Vista::Foto ? volver() : ver(Vista::Foto); });
        // Los mandos del modo foto.
        on("OnFocal", [this](const Value& v) { lenteDeFoto(v.asFloat(), foco_, apertura_); });
        on("OnApertura", [this](const Value& v) { lenteDeFoto(milimetros_, foco_, std::pow(2.0f, v.asFloat() * 0.5f)); });
        on("OnEnfoque", [this](const Value& v) { lenteDeFoto(milimetros_, v.asFloat(), apertura_); });
        on("OnInclinacion", [this](const Value& v) { balanceo_ = v.asFloat(); });
        on("OnExposicion", [this](const Value& v) { exponer(v.asFloat()); });
    }

    // La camara va la ultima: el coche ya esta donde se va a dibujar.
    void lateUpdate(float) override {
        const float dt = Mathf::min(Time::unscaledDeltaTime(), 0.05f);  // en modo foto el tiempo esta parado
        teclas();
        marco_ = en_estudio ? Quat{} : Quat::angleAxis(guinadaDelCoche(), Vec3::up());
        switch (estado.vista) {
            case Vista::Estudio: orbitar(dt); break;
            case Vista::Foto: orbitar(dt); break;
            case Vista::Persecucion: perseguir(dt); break;
            case Vista::Capo: fija({0.0f, 1.07f, -0.95f}, {0.0f, 0.80f, -6.0f}, 26.0f, dt); break;
            case Vista::Interior: fija({-0.34f, 1.045f, 0.24f}, {-0.31f, 0.86f, -4.0f}, 24.0f, dt); break;
            case Vista::Rueda: fija({-1.66f, 0.50f, -2.72f}, {-0.78f, 0.38f, -1.0f}, 26.0f, dt); break;
            case Vista::Detalle: rodar(dt); break;
        }
        const bool en_cabina = estado.vista == Vista::Interior ||
                               (estado.vista == Vista::Detalle && !estado.paseo && kDetalles[static_cast<std::size_t>(plano_)].dentro);
        if (en_cabina != en_cabina_) cabina(en_cabina);
        revelar();
    }

private:
    void ver(Vista v) {
        if (v == estado.vista) return;
        const bool era_foto = estado.vista == Vista::Foto;
        if (v == Vista::Foto) {
            anterior_ = estado.vista;
            const bool dentro = en_cabina_ || !cogerDesdeAqui();
            if (dentro) orbita_ = meta_ = kDeEntrada;  // desde el asiento se sale a verlo
            Time::setTimeScale(0.0f);
            lenteDeFoto(dentro ? 85.0f : milimetros_, 0.0f, 4.0f);
        } else if (era_foto) {
            Time::setTimeScale(1.0f);
            exponer(0.0f);
            balanceo_ = 0.0f;
        }
        estado.vista = v;
        toma_ = -1;
        corte_ = true;
        if (v == Vista::Estudio) {
            meta_ = kDeEntrada;
            lente(85.0f, 0.0f, 0.0f);
        } else if (v == Vista::Persecucion) {
            lente(28.0f, 0.0f, 0.0f);
        }
    }
    void volver() { ver(estado.vista == Vista::Foto && anterior_ != Vista::Detalle ? anterior_ : casa()); }
    void pasear(bool si) {
        estado.paseo = si;
        ver(si ? Vista::Detalle : casa());
    }
    // `foco` 0: enfoca lo que hay en el centro. `apertura` 0: todo enfocado.
    void lente(float milimetros, float foco, float apertura) {
        if (milimetros != milimetros_) entity().setField("Camera", "fov", coche::campoDeVision(milimetros));
        milimetros_ = estado.milimetros = milimetros;
        const bool desenfoque = apertura > 0.0f;
        if (desenfoque != desenfoque_) Graphics::setPost("depth_of_field", desenfoque);
        desenfoque_ = desenfoque;
        if (!desenfoque) return;
        Graphics::setPost("dof_auto_focus", foco <= 0.0f);
        if (foco > 0.0f) Graphics::setPost("dof_focus_distance", foco);
        Graphics::setPost("dof_aperture", apertura);
        Graphics::setPost("dof_focal_length", milimetros);
    }
    void exponer(float ev) {
        pedida_ = ev;
        revelar();
    }
    // Con el sol puesto la exposicion automatica se queda corta a proposito (la
    // noche es noche); una foto del coche se abre hasta que se ve la chapa.
    void revelar() {
        const float ev = pedida_ + 2.0f * Mathf::clamp01((2.5f - estado.elevacion_sol) / 4.0f);
        if (std::fabs(ev - ev_) < 0.005f) return;
        Graphics::setPost("exposure_compensation", ev);
        ev_ = ev;
    }
    // Dentro, los cristales casi no devuelven el salpicadero (los de verdad van
    // tratados) y el diafragma se abre: en el estudio la exposicion es fija.
    void cabina(bool si) {
        en_cabina_ = estado.en_cabina = si;
        const char* vidrio = si ? "Materiales/VidrioDentro.crmat" : "Materiales/Vidrio.crmat";
        coche.get().find("Cristales").asEntity().setMaterial(0, vidrio);
        if (en_estudio) exponer(si ? 0.5f : 0.0f);
    }
    void lenteDeFoto(float milimetros, float foco, float apertura) {
        foco_ = foco;
        apertura_ = apertura;
        lente(milimetros, foco, apertura > 15.0f ? 0.0f : apertura);  // a f/16 esta todo enfocado
    }

    struct Orbita {
        Vec3 centro;
        float guinada, cabeceo, distancia;  // grados desde el morro, grados, metros
    };
    static constexpr Orbita kDeEntrada{{0.0f, 0.60f, 0.0f}, 40.0f, 2.2f, 10.2f};

    Orbita orbita_ = kDeEntrada, meta_ = kDeEntrada;
    coche::Trazado via_;
    Vista anterior_ = Vista::Persecucion;
    Quat marco_;
    Vec3 mirada_, puesto_;
    float milimetros_ = 0.0f, foco_ = 0.0f, apertura_ = 4.0f, balanceo_ = 0.0f, guinada_ = 0.0f, vaiven_ = 0.0f;
    float mirar_x_ = 0.0f, mirar_y_ = 0.0f, sin_mirar_ = 10.0f, empuje_ = 0.0f, antes_ = 0.0f;
    bool desenfoque_ = true, arrastrando_ = false, corte_ = true;
    int toma_ = -1, plano_ = 0;
    float reloj_ = 0.0f, ev_ = 0.0f, pedida_ = 0.0f;
    bool en_cabina_ = false;

    Vista casa() const { return en_estudio ? Vista::Estudio : Vista::Persecucion; }
    float guinadaDelCoche() const {
        const Vec3 f = coche.get().forward();
        return std::atan2(-f.x, -f.z) * Mathf::rad2deg;
    }
    Vec3 delCoche(const Vec3& local) const {
        const Entity c = coche.get();
        return c.position() + c.right() * local.x + c.up() * local.y - c.forward() * local.z;
    }

    void teclas() {
        const Vista v = estado.vista;
        if (Input::keyDown("c") && v != Vista::Foto) {
            const Vista fuera = casa();
            ver(v == fuera ? (en_estudio ? Vista::Interior : Vista::Capo)
                : v == Vista::Capo ? Vista::Interior : v == Vista::Interior && !en_estudio ? Vista::Rueda : fuera);
        }
        if (Input::keyDown("v") && v != Vista::Foto) ver(v == Vista::Detalle ? casa() : Vista::Detalle);
        if (Input::keyDown("f")) v == Vista::Foto ? volver() : ver(Vista::Foto);
        if (Input::keyDown("p") && !en_estudio && v != Vista::Foto) pasear(!estado.paseo);
        if (Input::keyDown("Escape")) {
            if (v != casa()) volver();
            else if (!salir_a->empty()) Scene::load(salir_a.get());
        }
        // Quien coge el volante en el paseo vuelve a la camara de conducir.
        if (v == Vista::Detalle && !estado.paseo && !en_estudio && estado.velocidad > 12.0f) ver(casa());
    }

    // Todo acaba aqui: sitio, hacia donde mira y balanceo.
    void poner(const Vec3& sitio, const Vec3& mira, float balanceo = 0.0f) {
        entity().setPosition(sitio);
        Quat q = Quat::lookRotation(mira - sitio);
        if (balanceo != 0.0f) q = q * Quat::angleAxis(balanceo, Vec3{0.0f, 0.0f, 1.0f});
        entity().setQuaternion(q);
        puesto_ = sitio;
        mirada_ = mira;
        corte_ = false;
    }
    // La altura del suelo bajo un punto (el del estudio es y = 0).
    float suelo(const Vec3& p) const {
        if (en_estudio) return 0.0f;
        RaycastHit hit;
        return Physics::raycast(p + Vec3{0.0f, 3.0f, 0.0f}, Vec3::down(), 60.0f, &hit, coche.get()) ? hit.point.y : -Mathf::infinity;
    }

    // --- Alrededor del coche -------------------------------------------------------------
    Vec3 direccion(const Orbita& o) const {
        const float g = o.guinada * Mathf::deg2rad, c = o.cabeceo * Mathf::deg2rad;
        return marco_ * Vec3{std::sin(g) * std::cos(c), std::sin(c), -std::cos(g) * std::cos(c)};
    }
    // La orbita que pasa por donde esta la camara. Falso si esta encima del coche.
    bool cogerDesdeAqui() {
        marco_ = en_estudio ? Quat{} : Quat::angleAxis(guinadaDelCoche(), Vec3::up());
        const Vec3 centro{0.0f, 0.58f, 0.0f};
        const Vec3 d = marco_.inverse() * (entity().position() - coche.get().position() - centro);
        const float largo = d.length();
        if (largo < 2.2f) return false;
        meta_ = {centro, std::atan2(d.x, -d.z) * Mathf::rad2deg, std::asin(Mathf::clamp(d.y / largo, -1.0f, 1.0f)) * Mathf::rad2deg,
                 Mathf::min(largo, 30.0f)};
        orbita_ = meta_;
        return true;
    }
    void orbitar(float dt) {
        const bool foto = estado.vista == Vista::Foto;
        const Input::MouseState raton = Input::mouse();
        const bool encima = UI::pointerOverUi().asBool();
        if (Input::mouseButton(0, 1) || Input::mouseButton(1, 1)) arrastrando_ = !encima;  // tiene que empezar fuera de la interfaz
        if (arrastrando_ && Input::mouseButton(0)) {
            meta_.guinada += raton.dx * 0.20f;
            meta_.cabeceo += raton.dy * 0.15f;
        } else if (arrastrando_ && Input::mouseButton(1) && foto) {
            // El boton derecho desplaza el encuadre.
            const Quat q = Quat::lookRotation(-direccion(meta_));
            meta_.centro += marco_.inverse() * (q.right() * -raton.dx + q.up() * raton.dy) * (meta_.distancia * 0.0011f);
            meta_.centro.y = Mathf::clamp(meta_.centro.y, 0.05f, 6.0f);
        }
        if (!encima) meta_.distancia *= std::pow(0.90f, raton.wheel);
        meta_.guinada += Input::getGamepadAxis("rightx").asFloat() * 90.0f * dt;
        meta_.cabeceo += Input::getGamepadAxis("righty").asFloat() * 60.0f * dt;
        meta_.cabeceo = Mathf::clamp(meta_.cabeceo, foto ? -20.0f : -1.0f, 80.0f);
        meta_.distancia = Mathf::clamp(meta_.distancia, foto ? 0.8f : 3.4f, en_estudio ? 11.8f : 40.0f);

        const float k = coche::suave(9.0f, dt);
        orbita_.centro = Vec3::lerp(orbita_.centro, meta_.centro, k);
        orbita_.guinada += (meta_.guinada - orbita_.guinada) * k;
        orbita_.cabeceo += (meta_.cabeceo - orbita_.cabeceo) * k;
        orbita_.distancia += (meta_.distancia - orbita_.distancia) * k;
        const Vec3 centro = (en_estudio ? Vec3{} : coche.get().position()) + marco_ * orbita_.centro;
        Vec3 sitio = centro + direccion(orbita_) * orbita_.distancia;
        sitio.y = Mathf::max(sitio.y, suelo(sitio) + 0.10f);
        poner(sitio, centro, balanceo_);
    }

    // --- Conduciendo ---------------------------------------------------------------------
    // Mirar a los lados con el boton derecho o el stick; al soltar, vuelve.
    void mirar(float dt, float tope_x, float tope_y) {
        const Input::MouseState raton = Input::mouse();
        const float x = Input::getGamepadAxis("rightx").asFloat(), y = Input::getGamepadAxis("righty").asFloat();
        const bool a_mano = Input::mouseButton(1) || std::fabs(x) + std::fabs(y) > 0.05f;
        if (Input::mouseButton(1)) {
            mirar_x_ += raton.dx * 0.20f;
            mirar_y_ += raton.dy * 0.14f;
        }
        mirar_x_ = Mathf::clamp(mirar_x_ + x * 130.0f * dt, -tope_x, tope_x);
        mirar_y_ = Mathf::clamp(mirar_y_ + y * 70.0f * dt, -tope_y, tope_y);
        sin_mirar_ = a_mano ? 0.0f : sin_mirar_ + dt;
        if (sin_mirar_ > 1.2f) {
            const float k = coche::suave(3.0f, dt);
            mirar_x_ -= mirar_x_ * k;
            mirar_y_ -= mirar_y_ * k;
        }
    }
    // Lo que tarda la cabeza en seguir al coche al acelerar y al frenar.
    void medirEmpuje(float avance, float dt) {
        const float a = dt > 0.0f ? (avance - antes_) / dt : 0.0f;
        antes_ = avance;
        empuje_ += (Mathf::clamp(a, -12.0f, 12.0f) - empuje_) * coche::suave(5.0f, dt);
    }

    void perseguir(float dt) {
        const Entity c = coche.get();
        const Vec3 aqui = c.position(), v = c.velocity(), morro = c.forward();
        const float avance = Vec3::dot(v, morro), rapidez = v.length();
        medirEmpuje(avance, dt);
        mirar(dt, 180.0f, 35.0f);
        // Parado manda el morro; en marcha, hacia donde va: en un derrape la
        // camara ensena el costado.
        Vec3 rumbo = morro;
        if (avance > 3.0f) rumbo = Vec3::lerp(morro, v / rapidez, 0.55f * Mathf::clamp01((avance - 3.0f) / 10.0f));
        const float guinada = std::atan2(-rumbo.x, -rumbo.z) * Mathf::rad2deg;
        if (corte_) guinada_ = guinada;
        guinada_ += Mathf::deltaAngle(guinada_, guinada) * coche::suave(3.2f + rapidez * 0.10f, dt);
        const float corre = Mathf::clamp01(rapidez / 70.0f);
        const float lejos = 5.7f + 0.8f * corre + empuje_ * 0.05f;
        const Quat q = Quat::angleAxis(guinada_ - mirar_x_, Vec3::up());
        const float cabeceo = (9.0f + mirar_y_) * Mathf::deg2rad;
        const Vec3 centro = aqui + Vec3{0.0f, 0.95f, 0.0f};
        Vec3 atras = q * Vec3{0.0f, std::sin(cabeceo), std::cos(cabeceo)};
        atras.y -= morro.y * 0.7f;  // en las cuestas se inclina con la carretera
        atras = atras.normalized();
        RaycastHit hit;
        float largo = lejos;
        if (Physics::sphereCast(centro, 0.22f, atras, lejos, &hit, kCapas, c)) largo = Mathf::max(hit.distance, 2.2f);
        Vec3 sitio = centro + atras * largo;
        sitio.y = Mathf::max(sitio.y, suelo(sitio) + 0.35f);
        // El aire y el asfalto la sacuden un poco al correr.
        vaiven_ += dt * (4.0f + rapidez * 0.25f);
        const float temblor = 0.012f * corre * corre;
        sitio += Vec3{(Mathf::perlinNoise(vaiven_, 1.7f) - 0.5f) * temblor, (Mathf::perlinNoise(vaiven_, 9.1f) - 0.5f) * temblor, 0.0f};
        lente(28.0f - 8.0f * corre, 0.0f, 0.0f);
        poner(sitio, centro + q * Vec3{0.0f, -0.10f, -2.5f});
    }

    void fija(const Vec3& local, const Vec3& mira, float milimetros, float dt) {
        const Entity c = coche.get();
        medirEmpuje(Vec3::dot(c.velocity(), c.forward()), dt);
        const bool dentro = estado.vista == Vista::Interior;
        mirar(dt, dentro ? 110.0f : 60.0f, 30.0f);
        const Vec3 sitio = delCoche(local + (dentro ? Vec3{0.0f, 0.0f, empuje_ * 0.004f} : Vec3{}));
        const Vec3 d = mira - local;
        const Quat giro = Quat::angleAxis(-mirar_x_, Vec3::up()) * Quat::angleAxis(-mirar_y_, Vec3::right());
        lente(milimetros, 0.0f, 0.0f);
        entity().setPosition(sitio);
        const Vec3 hacia = giro * d;
        entity().setQuaternion(Quat::lookRotation(c.right() * hacia.x + c.up() * hacia.y - c.forward() * hacia.z, c.up()));
        puesto_ = sitio;
        corte_ = false;
    }

    // --- Planos: detalle y paseo -----------------------------------------------------------
    void rodar(float dt) {
        reloj_ += dt;
        const bool en_marcha = estado.paseo;
        if (toma_ < 0) {
            toma_ = 0;
            empezarPlano(en_marcha);
        }
        // Al borde de la carretera: espera al coche y lo sigue con el zoom.
        if (en_marcha && plano_ < 0) {
            const Vec3 mira = coche.get().position() + Vec3{0.0f, 0.55f, 0.0f};
            const Vec3 d = mira - puesto_;
            const float lejos = d.length();
            const bool pasado = Vec3::dot(coche.get().forward(), puesto_ - mira) < -32.0f;
            if (pasado || lejos > 190.0f || reloj_ > 14.0f) return siguiente(en_marcha);
            const float mm = Mathf::clamp(lejos * 4.6f, 24.0f, 110.0f);
            mirada_ = corte_ ? mira : Vec3::lerp(mirada_, mira, coche::suave(12.0f, dt));
            lente(mm, lejos, 3.5f);
            poner(puesto_, mirada_);
            return;
        }
        const Plano& p = en_marcha ? kEnMarcha[static_cast<std::size_t>(plano_)] : kDetalles[static_cast<std::size_t>(plano_)];
        const float k = Mathf::clamp01(reloj_ / p.segundos);
        const Quat q = Quat::angleAxis(guinadaDelCoche(), Vec3::up());  // sin el cabeceo de la suspension
        const Vec3 origen = coche.get().position();
        Vec3 sitio = origen + q * Vec3::lerp(p.desde, p.hasta, k);
        const Vec3 mira = origen + q * Vec3::lerp(p.mira_desde, p.mira_hasta, k);
        sitio.y = Mathf::max(sitio.y, suelo(sitio) + 0.18f);
        lente(p.milimetros, (mira - sitio).length(), p.apertura);
        poner(sitio, mira);
        if (reloj_ >= p.segundos) siguiente(en_marcha);
    }
    void siguiente(bool en_marcha) {
        ++toma_;
        empezarPlano(en_marcha);
    }
    void empezarPlano(bool en_marcha) {
        reloj_ = 0.0f;
        corte_ = true;
        if (!en_marcha) {
            plano_ = toma_ % static_cast<int>(kDetalles.size());
            return;
        }
        // Uno desde el borde y uno en marcha, por turnos.
        plano_ = toma_ % 2 == 0 && !via_.vacio() ? -1 : (toma_ / 2) % static_cast<int>(kEnMarcha.size());
        if (plano_ >= 0) return;
        const int i = via_.masCerca(coche.get().position());
        const float delante = 55.0f + estado.velocidad * 0.35f;
        const bool monte = (toma_ / 2) % 3 != 1;  // casi siempre al pie del monte: al fondo queda el mar
        puesto_ = via_.al(i, delante, monte ? 5.9f : -3.4f) + Vec3{0.0f, monte ? 1.15f : 0.45f, 0.0f};
        puesto_.y = Mathf::max(puesto_.y, suelo(puesto_) + 0.35f);
    }

    static constexpr std::uint32_t kCapas = Physics::kDefaultLayers;
};

CRAMION_SCRIPT(Camara)
