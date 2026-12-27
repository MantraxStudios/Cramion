// Los efectos del combate, en un solo objeto ("Efectos"):
//
//   - Particulas en la GPU: cada hijo es un VisualEffect que escucha un canal
//     (Polvo, Chispas, Trozos, Sangre, Humo). Aqui solo se apunta el evento
//     (Effects::pushEvent): un unico efecto dibuja todos los impactos.
//   - Marcas de bala y de sangre: calcomanias (Decal) que se reciclan.
//   - Trazadoras y vainas: objetos que se crean al empezar y se reutilizan.
//
// Los originales (Marca, Mancha, Trazadora, Vaina larga, Vaina corta) son hijos
// desactivados: se cambian en el editor y todas las copias salen iguales.
#include "Comun.h"

using namespace cramion;
using namespace juego;

class Efectos : public Script, public EfectosJuego {
public:
    static constexpr int kExecutionOrder = -50;
    Property<int> marcas{this, "marcas", 64, Range(8, 160), Tooltip("Marcas de bala a la vez; las mas viejas se reciclan")};
    Property<int> manchas{this, "manchas", 20, Range(4, 64), Tooltip("Manchas de sangre a la vez")};
    Property<float> rapidezTrazadora{this, "rapidezTrazadora", 240.0f, Range(50, 900)};

    void awake() override {
        mundo.efectos = this;
        const Entity trazo = Scene::find("Trazadora");
        grosor_ = trazo.scale().x;
        copias(Scene::find("Marca"), marcas, marca_);
        copias(Scene::find("Mancha"), manchas, sangre_);
        copias(trazo, 16, trazadora_);
        copias(Scene::find("Vaina larga"), 16, larga_);
        copias(Scene::find("Vaina corta"), 10, corta_);
        textura_.assign(marca_.size(), "");
        mancha_.assign(sangre_.size(), "");
        vuelo_.resize(trazadora_.size());
    }
    void onDestroy() override {
        if (mundo.efectos == this) mundo.efectos = nullptr;
    }

    void impacto(Superficie s, const Vec3& punto, const Vec3& normal, const Vec3& direccion) override {
        const FichaSuperficie& f = ficha(s);
        const Vec3 rebote = Vec3::reflect(direccion, normal);
        const Vec3 sale = (normal * 0.75f + rebote * 0.25f).normalized();
        const Vec3 fuera = punto + normal * 0.02f;
        if (f.cuanto_polvo > 0.0f) {
            Effects::pushEvent("Polvo", 0, fuera, sale * azar(1.4f, 2.4f), f.polvo, Mathf::lerp(0.45f, 1.0f, f.cuanto_polvo) * azar(0.85f, 1.25f));
        }
        if (f.chispas > 0) Effects::pushEvent("Chispas", 0, fuera, (normal * 0.4f + rebote * 0.6f) * azar(4.5f, 8.0f), Vec3::one(), 1.0f);
        Effects::pushEvent("Trozos", s == Superficie::Cristal ? 1 : 0, fuera, sale * azar(2.0f, 3.4f), f.trozo, 1.0f);
        suena(f.impacto, f.impactos, punto, 0.75f);
        if (s == Superficie::Metal && azarEntero(5) == 0) suena("rebote", 2, punto, 0.5f);
        if (f.marca[0] != '\0') {
            marca(marca_, textura_, siguiente_marca_, std::string("bala_") + f.marca, s != Superficie::Cristal, punto, normal,
                  f.marca_cm * 0.01f * azar(0.85f, 1.2f), 0.08f);
        }
    }

    void sangre(const Vec3& punto, const Vec3& direccion, bool cabeza) override {
        Effects::pushEvent("Sangre", 0, punto, direccion * azar(1.5f, 2.6f), Vec3::one(), cabeza ? 1.4f : 1.0f);
        // Lo que sigue la bala mancha la pared o el suelo de detras.
        RaycastHit h;
        const Vec3 cae = (direccion + Vec3{azar(-0.2f, 0.2f), azar(-0.5f, 0.0f), azar(-0.2f, 0.2f)}).normalized();
        if (azarEntero(cabeza ? 1 : 2) == 0 && rayo(punto + direccion * 0.3f, cae, 2.6f, &h, kPared)) {
            marca(sangre_, mancha_, siguiente_mancha_, "sangre_" + std::to_string(1 + azarEntero(3)), false, h.point, h.normal, azar(0.45f, 0.9f), 0.2f);
        }
    }
    void charco(const Vec3& suelo) override {
        RaycastHit h;
        if (rayo(suelo + Vec3{0, 0.4f, 0}, Vec3::down(), 1.2f, &h, kPared)) {
            marca(sangre_, mancha_, siguiente_mancha_, "charco_sangre", false, h.point, h.normal, azar(0.8f, 1.1f), 0.12f);
        }
    }

    void trazadora(const Vec3& desde, const Vec3& hasta) override {
        const float largo = Vec3::distance(desde, hasta);
        if (largo < 5.0f || vuelo_.empty()) return;
        Vuelo& v = vuelo_[siguiente_trazo_ % vuelo_.size()];
        const Entity e = trazadora_[siguiente_trazo_++ % vuelo_.size()];
        v.desde = desde;
        v.direccion = (hasta - desde) / largo;
        v.largo = largo;
        v.va = azar(0.5f, 3.0f);
        v.vuela = true;
        e.setActive(true);
        e.setQuaternion(Quat::lookRotation(v.direccion));
        e.setPosition(desde + v.direccion * v.va);
    }

    void vaina(const Vec3& donde, const Vec3& velocidad, bool larga) override {
        std::vector<Entity>& lista = larga ? larga_ : corta_;
        int& i = larga ? siguiente_larga_ : siguiente_corta_;
        if (lista.empty()) return;
        const Entity e = lista[static_cast<std::size_t>(i++) % lista.size()];
        e.setActive(true);
        e.setPosition(donde);
        e.setRotation(Vec3{azar(-20.0f, 20.0f), azar(0.0f, 360.0f), azar(-20.0f, 20.0f)});
        e.setVelocity(velocidad);
        e.setAngularVelocity(Vec3{azar(-25.0f, 25.0f), azar(-15.0f, 15.0f), azar(-25.0f, 25.0f)});
        invoke([donde] { suena("vaina", 4, donde + Vec3{0, -1.4f, 0}, 0.5f); }, azar(0.45f, 0.6f));
    }

    void humo(const Vec3& donde, const Vec3& velocidad, float tamano) override {
        Effects::pushEvent("Humo", 0, donde, velocidad, Vec3{0.75f, 0.74f, 0.72f}, tamano);
    }

    void update(float dt) override {
        for (std::size_t i = 0; i < vuelo_.size(); ++i) {
            Vuelo& v = vuelo_[i];
            if (!v.vuela) continue;
            v.va += rapidezTrazadora * dt;
            if (v.va >= v.largo - 0.5f) {
                v.vuela = false;
                trazadora_[i].setActive(false);
                continue;
            }
            const float estira = std::min(3.2f, v.largo - v.va);
            trazadora_[i].setPosition(v.desde + v.direccion * v.va);
            trazadora_[i].setScale(Vec3{grosor_, grosor_, estira});
        }
    }

private:
    struct Vuelo {
        Vec3 desde, direccion;
        float largo = 0.0f, va = 0.0f;
        bool vuela = false;
    };

    // n copias desactivadas de un hijo, colgadas de aqui.
    void copias(const Entity& original, int n, std::vector<Entity>& lista) {
        if (original.id() == 0) return;
        original.setActive(false);
        for (int i = 0; i < n; ++i) {
            const Entity e = Scene::instantiate(original).asEntity();
            if (e.id() == 0) return;
            e.setActive(false);
            lista.push_back(e);
        }
    }

    // La calcomania proyecta hacia abajo por su Y: se pone con +Y en la normal.
    // Cambiar la imagen va por JSON: solo si no es la que ya tenia.
    void marca(std::vector<Entity>& lista, std::vector<std::string>& puestas, int& i, const std::string& imagen, bool relieve,
               const Vec3& punto, const Vec3& normal, float lado, float hondo) {
        if (lista.empty()) return;
        const std::size_t k = static_cast<std::size_t>(i++) % lista.size();
        const Entity e = lista[k];
        const Quat gira = Quat::fromToRotation(Vec3::up(), normal) * Quat::angleAxis(azar(0.0f, 360.0f), Vec3::up());
        e.setPosition(punto);
        e.setQuaternion(gira);
        e.setScale(Vec3{lado, hondo, lado});
        if (puestas[k] != imagen) {
            puestas[k] = imagen;
            const std::string ruta = "Texturas/Calcos/" + imagen;
            e.setComponent("Decal", Value{{"texture", ruta + ".png"}, {"normal_texture", relieve ? ruta + "_n.png" : std::string()}});
        }
        e.setActive(true);
    }

    std::vector<Entity> marca_, sangre_, trazadora_, larga_, corta_;
    std::vector<std::string> textura_, mancha_;
    float grosor_ = 0.04f;
    std::vector<Vuelo> vuelo_;
    int siguiente_marca_ = 0, siguiente_mancha_ = 0, siguiente_larga_ = 0, siguiente_corta_ = 0;
    std::size_t siguiente_trazo_ = 0;
};

CRAMION_SCRIPT(Efectos)
