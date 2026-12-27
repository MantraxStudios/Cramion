// Pruebas del fuego y el humo simulados, en consola y sin GPU: los ajustes de
// fabrica, las cuentas que van a la simulacion (gfx::FireVolumes), el componente
// FireVolume (encendido, duracion, bucle, apagado, borrado, guardar y leer) y los
// incendios del componente Fire que usan el mismo sistema. La simulacion entera, con
// GPU, la comprueba GpuFireVolume (cramion_render_bench --fire hoguera --fire-test).

#include <CramionCore/ecs/Components.h>
#include <CramionCore/ecs/SceneSerializer.h>
#include <CramionCore/ecs/World.h>
#include <CramionCore/fire/Fire.h>
#include <CramionCore/fire/FireVolume.h>

#include <CramionFX/vk/FireVolumes.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

using namespace cramion;
using core::Vec3;
using gfx::FirePreset;
using gfx::FireVolumeDesc;
using gfx::FireVolumes;

namespace {

int failures = 0;
int checks = 0;

void check(bool condition, const char* what, const std::string& detail = {}) {
    ++checks;
    if (condition) {
        std::printf("  ok   %s\n", what);
    } else {
        ++failures;
        std::printf("  FALLO %s%s%s\n", what, detail.empty() ? "" : ": ", detail.c_str());
    }
}

bool almost(float a, float b, float tolerance = 1.0e-3f) { return std::fabs(a - b) <= tolerance; }

constexpr int kPresets = static_cast<int>(FirePreset::Count);

bool finite(const gfx::GpuFireVolume& g) {
    const auto whole = [&](const core::Vec4& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
    };
    return whole(g.box_min) && whole(g.box_size) && whole(g.source) && whole(g.source_size) && whole(g.emit) && whole(g.motion) &&
           whole(g.decay) && whole(g.burn) && whole(g.tongues) && whole(g.flow) && whole(g.flame) && whole(g.heat) && whole(g.smoke) &&
           whole(g.wind) && whole(g.detail) && whole(g.fade) && whole(g.zone) && whole(g.shape);
}

void testPresets() {
    std::printf("Los de fabrica\n");
    bool named = true;
    bool sound = true;
    bool same = true;
    for (int i = 0; i < kPresets; ++i) {
        const auto preset = static_cast<FirePreset>(i);
        named = named && fire::firePresetNamed(fire::firePresetName(preset)) == preset;
        const FireVolumeDesc d = FireVolumes::preset(preset);
        sound = sound && d.size.x > 0.0f && d.size.y > d.flame_height && d.source_size.x < 0.5f * d.size.x && d.smoke_life > 0.0f &&
                (d.flame > 0.0f || d.smoke_source > 0.0f);
        // El componente, con esos ajustes y sin escala, pide lo mismo.
        fire::FireVolume f;
        f.prepare(preset);
        const FireVolumeDesc made = fire::describe(f, Vec3{1.0f, 2.0f, 3.0f}, Vec3{1.0f, 1.0f, 1.0f}, 0.0f, Vec3{});
        same = same && made.source == d.source && almost(made.source_size.x, d.source_size.x) && almost(made.source_size.y, d.source_size.y) &&
               almost(made.flame_height, d.flame_height) && almost(made.soot, d.soot) && almost(made.smoke_color.x, d.smoke_color.x, 2.0e-3f) &&
               almost(made.size.y, d.size.y) && almost(made.blast, d.blast) && made.floor == d.floor;
    }
    check(named, "cada uno se encuentra por su nombre");
    check(fire::firePresetNamed("explosion") == FirePreset::Explosion && fire::firePresetNamed("EXPLOSIÓN") == FirePreset::Explosion &&
              fire::firePresetNamed("burning car") == FirePreset::Car && fire::firePresetNamed("Humo Negro") == FirePreset::BlackSmoke,
          "sin contar acentos ni mayusculas, y en ingles");
    check(fire::firePresetNamed("barbacoa") == FirePreset::Count, "uno que no existe");
    check(sound, "la caja deja sitio a la llama y al humo");
    check(same, "el componente con un ajuste de fabrica pide lo mismo que el de fabrica");
}

void testNumbers() {
    std::printf("Las cuentas de la rejilla\n");
    bool multiple = true;
    bool fits = true;
    bool cubic = true;
    for (const Vec3 size : {Vec3{1.5f, 3.0f, 1.5f}, Vec3{0.8f, 1.5f, 0.8f}, Vec3{9.0f, 24.0f, 9.0f}, Vec3{40.0f, 60.0f, 25.0f}, Vec3{0.1f, 0.1f, 0.1f}}) {
        for (const float across : {16.0f, 40.0f, 64.0f, 88.0f, 400.0f}) {
            constexpr std::int64_t kMost = 270000;
            const std::array<std::int32_t, 3> n = FireVolumes::gridFor(size, across, kMost);
            multiple = multiple && n[0] % 8 == 0 && n[1] % 8 == 0 && n[2] % 8 == 0 && n[0] >= 16 && n[1] >= 16 && n[2] >= 16;
            fits = fits && static_cast<std::int64_t>(n[0]) * n[1] * n[2] <= kMost;
            const float cell = size.x / static_cast<float>(n[0]);
            const float tall = size.y / static_cast<float>(n[1]);
            cubic = cubic && (n[1] == 16 || n[0] == 16 || (tall < 1.35f * cell && cell < 1.35f * tall));
        }
    }
    check(multiple, "celdas de ocho en ocho (la presion usa cuatro niveles)");
    check(fits, "nunca mas de las que se dejan");
    check(cubic, "celdas casi cubicas");

    // Siete fuegos que piden lo mas fino a la vez: caben todos (algo menos finos) y ninguno se
    // queda sin rejilla, que seria quedarse sin verse.
    std::vector<FireVolumes::GridWish> wishes;
    for (int i = 0; i < kPresets; ++i) wishes.push_back({FireVolumes::preset(static_cast<FirePreset>(i)).size, 64.0f});
    const auto cells = [](const std::array<std::int32_t, 3>& n) { return static_cast<std::int64_t>(n[0]) * n[1] * n[2]; };
    std::int64_t alone = 0;
    for (const FireVolumes::GridWish& w : wishes) alone += cells(FireVolumes::gridFor(w.size, w.across, 270000));
    const auto shared = FireVolumes::shareGrids(wishes, 270000, 1000000);
    std::int64_t together = 0;
    bool all_have = shared.size() == wishes.size();
    for (const std::array<std::int32_t, 3>& n : shared) {
        together += cells(n);
        all_have = all_have && n[0] >= 16 && n[1] >= 16 && n[2] >= 16 && cells(n) >= 60000;
    }
    check(alone > 1000000 && together <= 1000000 && all_have, "si no caben todos, todos algo menos finos: nadie desaparece",
          std::to_string(alone) + " -> " + std::to_string(together));
    const auto single = FireVolumes::shareGrids({wishes[0]}, 270000, 1000000);
    check(single.size() == 1 && single[0] == FireVolumes::gridFor(wishes[0].size, 64.0f, 270000), "uno solo, con la que pide");

    // El viento ensancha la caja hacia donde se lleva el humo, y la fuente se queda dentro.
    FireVolumeDesc d = FireVolumes::preset(FirePreset::BlackSmoke);
    const FireVolumeDesc calm = d;
    FireVolumes::fitWind(d);
    check(almost(d.size.x, calm.size.x) && almost(d.offset.x, 0.0f), "sin viento la caja no cambia");
    d.wind = Vec3{5.0f, 0.0f, 0.0f};
    FireVolumes::fitWind(d);
    check(d.size.x > calm.size.x + 1.0f && almost(d.size.z, calm.size.z), "con viento hacia +X crece por X", std::to_string(d.size.x));
    check(d.offset.x > 0.5f && d.offset.x - 0.5f * d.size.x < -d.source_size.x, "se corre hacia alli sin dejar fuera lo que arde");

    // Los ajustes mas raros no dan numeros imposibles.
    FireVolumeDesc odd;
    odd.source_size = Vec3{0.0f, -3.0f, std::numeric_limits<float>::quiet_NaN()};
    odd.flame_height = 0.0f;
    odd.flame_temperature = 1.0e9f;
    odd.smoke_life = 0.0f;
    odd.buoyancy = -5.0f;
    odd.turbulence = -1.0f;
    odd.flame_tint = Vec3{0.0f, 0.0f, 0.0f};
    odd.wind = Vec3{300.0f, 0.0f, -300.0f};
    bool all = finite(FireVolumes::tune(odd, {16, 16, 16}, 0.05f, Vec3{}));
    for (int i = 0; i < kPresets; ++i) all = all && finite(FireVolumes::tune(FireVolumes::preset(static_cast<FirePreset>(i)), {40, 80, 40}, 0.04f, Vec3{}));
    check(all, "todo lo que va a la GPU es un numero");

    // La llama alta dura mas y sube mas deprisa.
    FireVolumeDesc low = FireVolumes::preset(FirePreset::Campfire);
    FireVolumeDesc tall = low;
    tall.flame_height = 4.0f * low.flame_height;
    const gfx::GpuFireVolume a = FireVolumes::tune(low, {40, 80, 40}, 0.04f, Vec3{});
    const gfx::GpuFireVolume b = FireVolumes::tune(tall, {40, 80, 40}, 0.04f, Vec3{});
    check(b.decay.x < a.decay.x && b.flow.x > a.flow.x, "una llama mas alta vive mas y sube mas deprisa");
}

void testLamp() {
    std::printf("La luz de la llama\n");
    const FireVolumeDesc d = FireVolumes::preset(FirePreset::Campfire);
    FireVolumes::Lamp state;
    scene::PointLight light;
    check(FireVolumes::lamp(nullptr, d, 0.0f, 0.016f, state, light) && light.intensity > 0.0f && light.position.y > 0.1f,
          "sin saber aun como es la llama, la de costumbre");
    FireVolumes::Emission seen;
    seen.position = Vec3{0.02f, 0.5f, 0.0f};
    seen.color = Vec3{2.0f, 0.9f, 0.2f};
    seen.radius = 0.3f;
    for (int i = 0; i < 60; ++i) FireVolumes::lamp(&seen, d, 0.0f, 0.016f, state, light);
    const float bright = light.intensity;
    check(almost(light.color.x, 1.0f, 0.01f) && light.color.y > light.color.z, "con el color de la que se ve");
    const Vec3 place = light.position;
    seen.position.x += 0.03f;
    seen.color = seen.color * 0.5f;
    for (int i = 0; i < 60; ++i) FireVolumes::lamp(&seen, d, 0.0f, 0.016f, state, light);
    check(light.intensity < 0.6f * bright, "baja si la llama baja");
    check(almost(light.position.x, place.x), "un meneo no la mueve (sus sombras no se rehacen)");
    FireVolumeDesc out = d;
    out.flame = 0.0f;
    FireVolumes::Lamp none;
    check(!FireVolumes::lamp(nullptr, out, 0.0f, 0.016f, none, light), "sin llama no hay luz");
}

struct Scene {
    ecs::World world;
    ecs::Entity entity;
    fire::FireVolume& fire;
    explicit Scene(FirePreset preset) : entity(world.create("Fuego")), fire(entity.add<fire::FireVolume>()) { fire.prepare(preset); }
    void run(float seconds, fire::FireMode mode = fire::FireMode::Play) {
        for (int i = 0; i < static_cast<int>(std::lround(seconds * 30.0f)); ++i) fire::updateFireVolumes(world, 1.0f / 30.0f, mode);
    }
};

void testLife() {
    std::printf("Encender, arder y apagarse\n");
    {
        Scene s(FirePreset::Campfire);
        s.run(0.2f);
        const float early = fire::info(s.entity).level;
        s.run(2.0f);
        check(early > 0.05f && early < 0.6f && almost(fire::info(s.entity).level, 1.0f), "prende poco a poco", std::to_string(early));
        check(fire::isBurning(s.entity), "arde");
        check(fire::flameHeatAt(s.world, Vec3{0.0f, 0.4f, 0.0f}) > 0.8f && fire::flameHeatAt(s.world, Vec3{3.0f, 0.4f, 0.0f}) <= 0.0f,
              "quema dentro de la llama y no a tres metros");
        check(fire::heatAt(s.world, Vec3{0.0f, 0.4f, 0.0f}) > 0.8f, "Fire.heatAt cuenta sus llamas");
        fire::stop(s.entity);
        s.run(2.0f);
        check(!fire::isBurning(s.entity) && !fire::info(s.entity).finished, "al apagarlo queda el humo");
        s.run(20.0f);
        check(fire::info(s.entity).finished && s.entity.valid(), "y se deshace; el objeto se queda");
        const std::uint64_t before = fire::info(s.entity).id;
        fire::play(s.entity);
        s.run(1.0f);
        check(fire::isBurning(s.entity) && fire::info(s.entity).id != before, "al encenderlo otra vez, con aire limpio");
        fire::stop(s.entity, true);
        check(fire::info(s.entity).finished && !fire::isBurning(s.entity), "stop de golpe: nada");
    }
    {
        Scene s(FirePreset::Torch);
        s.fire.play_on_start = false;
        s.run(1.0f);
        check(!fire::info(s.entity).started, "sin 'Encender al empezar' espera");
        fire::play(s.entity);
        s.run(1.5f);
        check(fire::isBurning(s.entity), "hasta que se le dice");
        s.run(1.0f, fire::FireMode::Paused);
        const float time = fire::info(s.entity).time;
        s.run(1.0f, fire::FireMode::Paused);
        check(almost(fire::info(s.entity).time, time), "en pausa no pasa el tiempo");
    }
    {
        Scene s(FirePreset::Campfire);
        s.fire.simulate_in_editor = false;
        s.run(1.0f, fire::FireMode::Edit);
        check(!fire::isBurning(s.entity), "en el editor, solo si se pide");
        s.fire.simulate_in_editor = true;
        s.run(1.5f, fire::FireMode::Edit);
        check(fire::isBurning(s.entity), "y al pedirlo arde");
        const std::uint64_t before = fire::info(s.entity).id;
        s.run(0.1f);
        check(fire::info(s.entity).id != before && fire::info(s.entity).level < 0.5f, "al darle a Play empieza de cero");
    }
    {
        Scene s(FirePreset::Explosion);
        s.run(0.2f);
        check(!fire::info(s.entity).playing && fire::info(s.entity).started, "la explosion arde un instante");
        s.run(40.0f);
        check(fire::info(s.entity).finished, "y su humo se acaba");
    }
    {
        Scene s(FirePreset::Explosion);
        s.fire.loop = true;
        int bangs = 0;
        bool was = false;
        for (int i = 0; i < 30 * 20; ++i) {
            fire::updateFireVolumes(s.world, 1.0f / 30.0f, fire::FireMode::Play);
            const bool now = fire::info(s.entity).playing;
            bangs += now && !was ? 1 : 0;
            was = now;
        }
        check(bangs >= 3 && bangs <= 6, "en bucle vuelve a explotar", std::to_string(bangs));
    }
    {
        ecs::World world;
        const ecs::Entity e = fire::spawn(world, FirePreset::Campfire, Vec3{4.0f, 0.0f, 0.0f}, 2.0f, 1.0f);
        for (int i = 0; i < 30; ++i) fire::updateFireVolumes(world, 1.0f / 30.0f, fire::FireMode::Play);
        check(e.valid() && fire::flameHeatAt(world, Vec3{4.0f, 1.0f, 0.0f}) > 0.5f, "spawn: uno el doble de grande en su sitio");
        for (int i = 0; i < 30 * 30; ++i) fire::updateFireVolumes(world, 1.0f / 30.0f, fire::FireMode::Play);
        check(!e.valid(), "con segundos, se borra solo");
    }
}

void testScene() {
    std::printf("Guardar y leer\n");
    fire::registerFireComponents();
    ecs::World world;
    const ecs::Entity e = world.create("Antorcha");
    std::string error;
    check(ecs::componentFromJson(world, e, "FireVolume", R"({"preset": "Antorcha", "flame_height": 0.5})", &error), "se anade con solo su nombre", error);
    const fire::FireVolume& f = e.get<fire::FireVolume>();
    check(!f.ground && almost(f.flame_height, 0.5f) && almost(f.exit_speed, 0.35f), "el ajuste de fabrica y, encima, lo que se cambia");
    const std::string text = ecs::serializeWorld(world);
    check(text.find("\"preset\"") == std::string::npos && text.find("\"flame_height\"") != std::string::npos,
          "se guardan los valores, no el nombre del ajuste");
    ecs::World again;
    check(ecs::deserializeWorld(again, text, &error), "la escena se vuelve a leer", error);
    int found = 0;
    for (const entt::entity handle : again.registry().view<fire::FireVolume>()) {
        const auto& g = again.registry().get<fire::FireVolume>(handle);
        found += !g.ground && almost(g.flame_height, 0.5f) && almost(g.source_size.x, f.source_size.x) && almost(g.smoke_life, f.smoke_life) ? 1 : 0;
    }
    check(found == 1, "con los mismos ajustes");
    check(ecs::componentFromJson(world, e, "FireVolume", R"({"preset": "Explosion"})") && e.get<fire::FireVolume>().blast > 1.0f &&
              e.get<fire::FireVolume>().duration > 0.0f,
          "cambiar de ajuste a uno puesto");
    // Las escenas de antes: el Fire de siempre no cambia.
    const ecs::Entity old = world.create("Incendio");
    check(ecs::componentFromJson(world, old, "Fire", R"({"size": 40, "flame_height": 2.5, "smoke_rise": 3})") &&
              almost(old.get<fire::Fire>().flame_height, 2.5f) && almost(old.get<fire::Fire>().size, 40.0f),
          "el componente Fire se lee igual que antes");
}

void testScale() {
    std::printf("La escala y el giro del objeto\n");
    fire::FireVolume f;
    f.prepare(FirePreset::Car);
    const FireVolumeDesc one = fire::describe(f, Vec3{}, Vec3{1.0f, 1.0f, 1.0f}, 0.0f, Vec3{});
    const FireVolumeDesc two = fire::describe(f, Vec3{}, Vec3{2.0f, 2.0f, 2.0f}, 1.0f, Vec3{});
    check(almost(two.flame_height, 2.0f * one.flame_height) && almost(two.source_size.z, 2.0f * one.source_size.z) && almost(two.size.y, 2.0f * one.size.y, 0.01f),
          "el doble de escala, el doble de fuego");
    check(almost(two.yaw, 1.0f) && two.size.x > 2.0f * two.source_size.x, "girado, la caja sigue teniendolo dentro");
    const FireVolumeDesc wide = fire::describe(f, Vec3{}, Vec3{-1.0f, 1.0f, 3.0f}, 0.0f, Vec3{});
    check(wide.source_size.x > 0.0f && almost(wide.source_size.z, 3.0f * one.source_size.z), "una escala negativa o desigual no rompe nada");
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // si algo revienta, se ve donde
    std::printf("=== Pruebas del fuego y el humo simulados ===\n");
    testPresets();
    testNumbers();
    testLamp();
    testLife();
    testScene();
    testScale();
    std::printf("%d comprobaciones, %d fallos\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
