// Plantas y arbustos de la hierba, especie a especie (lo incluye TerrainTests.cpp):
// guardar y leer, las escenas de antes, las mezclas, los guiones y las mallas.

ecs::Entity grassTerrain(ecs::World& world, const char* fields = nullptr) {
    ecs::Entity e = world.create("Terreno");
    e.add<Terrain>();
    e.add<foliage::Grass>();
    std::string error;
    if (fields != nullptr && !ecs::componentFromJson(world, e, "Grass", fields, &error)) check(false, ("la hierba se lee: " + error).c_str());
    return e;
}

bool samePlants(const std::vector<gfx::GrassPlant>& a, const std::vector<gfx::GrassPlant>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].kind != b[i].kind || a[i].weight != b[i].weight || a[i].size != b[i].size || a[i].patches != b[i].patches) return false;
    }
    return true;
}

void testGrassSpecies() {
    std::printf("\nPlantas por especies\n");
    using asset::PlantKind;
    using foliage::GrassMix;
    using foliage::GrassPreset;
    const auto at = [](PlantKind kind) { return static_cast<std::size_t>(kind); };
    foliage::registerFoliageComponents();

    // --- Las escenas de antes abren igual ---
    {
        ecs::World world;
        const ecs::Entity old = grassTerrain(world, R"({"layer":1,"plants_mix":"Prado","plant_density":3.0})");
        const foliage::Grass& g = old.get<foliage::Grass>();
        check(g.mix == GrassMix::Meadow && samePlants(g.plantsInUse(), foliage::grassMixPlants(GrassMix::Meadow)),
              "una escena de antes conserva su mezcla");
        check(std::abs(g.desc().plant_density - 3.0f) < 1e-5f, "y sus plantas por m2");
        bool only_old = true;
        for (const gfx::GrassPlant& p : g.plantsInUse()) only_old = only_old && p.kind <= static_cast<int>(PlantKind::Shrub);
        check(only_old, "sin ninguna especie nueva");
        check(ecs::componentToJson(world, old, "Grass").find("species_") == std::string::npos, "y al guardarla no gana claves");
        const ecs::Entity empty = grassTerrain(world, "{}");
        check(empty.get<foliage::Grass>().mix == GrassMix::Automatic, "sin decir la mezcla sigue siendo la automatica");
    }

    // --- Las piedras, en su propia capa ---
    {
        ecs::World world;
        const ecs::Entity e = grassTerrain(world, R"({"plants_mix":"Por especies","species_llanten":true})");
        foliage::Grass& g = e.get<foliage::Grass>();
        g.setSpecies(PlantKind::Stones, {true, 1.0f, 1.0f});
        g.setSpecies(PlantKind::Pebbles, {true, 1.0f, 1.0f});
        const auto find = [](const std::vector<gfx::GrassPlant>& plants, PlantKind kind) {
            for (const gfx::GrassPlant& p : plants) {
                if (p.kind == static_cast<int>(kind)) return p;
            }
            return gfx::GrassPlant{};
        };
        const gfx::GrassPlant loose = find(g.plantsInUse(), PlantKind::Stones);
        check(loose.kind == static_cast<int>(PlantKind::Stones) && loose.layer == -1, "de fabrica, las piedras van donde la hierba");
        g.stone_layer = 5;
        g.stone_tint = core::Vec3{1.2f, 1.1f, 1.0f};
        const std::string saved = ecs::componentToJson(world, e, "Grass");
        ecs::World other;
        const ecs::Entity copy = grassTerrain(other, saved.c_str());
        const std::vector<gfx::GrassPlant> plants = copy.get<foliage::Grass>().plantsInUse();
        const gfx::GrassPlant stones = find(plants, PlantKind::Stones);
        const gfx::GrassPlant pebbles = find(plants, PlantKind::Pebbles);
        check(stones.layer == 5 && pebbles.layer == 5 && std::abs(stones.tint.x - 1.2f) < 1e-4f && stones.moisture < 0.0f,
              "con su capa, alli, con su color y tambien en la orilla (y se guarda)");
        check(stones.weight > loose.weight * 5.0f, "y muchas mas que entre la hierba");
        check(find(plants, PlantKind::Broadleaf).layer == -1, "las plantas siguen en la hierba");
    }

    // --- Guardar y leer, con todas las mezclas ---
    {
        bool same = true;
        bool drawn = true;
        for (std::size_t i = 0; i <= foliage::kGrassPresetNames.size(); ++i) {
            ecs::World world;
            const ecs::Entity e = grassTerrain(world);
            foliage::Grass& g = e.get<foliage::Grass>();
            if (i < foliage::kGrassPresetNames.size()) {
                g.prepare(static_cast<GrassPreset>(i));
            } else {
                g.mix = GrassMix::Species;
                g.species = foliage::newTerrainSpecies();
            }
            // Y retoques sueltos: una apagada con sus numeros cambiados tambien se guarda.
            g.species_amount = 1.35f;
            g.species_groves = 0.4f;
            g.species[at(PlantKind::Bramble)] = {true, 2.25f, 0.8f};
            g.species[at(PlantKind::Reed)] = {false, 0.5f, 1.4f};
            const std::string text = ecs::componentToJson(world, e, "Grass");
            const ecs::Entity other = grassTerrain(world, text.c_str());
            const foliage::Grass& read = other.get<foliage::Grass>();
            same = same && read.mix == GrassMix::Species && read.species == g.species &&
                   std::abs(read.species_amount - g.species_amount) < 1e-5f &&
                   std::abs(read.species_groves - g.species_groves) < 1e-5f && ecs::componentToJson(world, other, "Grass") == text;
            float sum = 0.0f;
            for (const gfx::GrassPlant& p : read.desc().plants) sum += p.weight;
            drawn = drawn && std::abs(sum - read.desc().plant_density) < 1e-4f && sum > 0.0f && sum < 40.0f;
        }
        check(same, "cada mezcla se guarda y se lee igual, con sus cantidades y tamanos");
        check(drawn, "la densidad es la suma de lo que pide cada especie");
        ecs::World world;
        const ecs::Entity none = grassTerrain(world);
        none.get<foliage::Grass>().prepare(GrassPreset::None);
        const ecs::Entity read = grassTerrain(world, ecs::componentToJson(world, none, "Grass").c_str());
        check(read.get<foliage::Grass>().mix == GrassMix::Species && read.get<foliage::Grass>().desc().plants.empty(),
              "con todas apagadas, al abrirla siguen apagadas");
    }

    // --- Encender una con otra mezcla puesta ---
    {
        ecs::World world;
        const ecs::Entity e = grassTerrain(world, R"({"plants_mix":"Prado","plant_density":3.0})");
        foliage::Grass& g = e.get<foliage::Grass>();
        const std::size_t before = g.plantsInUse().size();
        g.setSpecies(PlantKind::Boxwood, true);
        check(g.mix == GrassMix::Species && g.speciesState(PlantKind::Boxwood).on && g.speciesState(PlantKind::TallGrass).on &&
                  g.plantsInUse().size() == before + 1,
              "al encender una se quedan las que habia");
        const float with = g.desc().plant_density;
        check(with > 2.9f && with < 3.2f, "y en la misma cantidad");
        g.setSpecies(PlantKind::TallGrass, false);
        check(!g.speciesState(PlantKind::TallGrass).on && g.plantsInUse().size() == before, "apagar una solo quita esa");

        // Lo mismo desde JSON (el MCP) y desde un guion (setField).
        const ecs::Entity by_json = grassTerrain(world, R"({"plants_mix":"Prado","plant_density":3.0})");
        std::string error;
        ecs::componentFromJson(world, by_json, "Grass", R"({"species_boj":true})", &error);
        check(by_json.get<foliage::Grass>().species[at(PlantKind::Boxwood)].on && by_json.get<foliage::Grass>().species[at(PlantKind::TallGrass)].on,
              "por JSON, igual");
        const ecs::Entity by_script = grassTerrain(world, R"({"plants_mix":"Prado","plant_density":3.0})");
        foliage::Grass& s = by_script.get<foliage::Grass>();
        const auto set = [&s](const char* key, scripting::PostValue value) {
            scripting::PostFieldVisitor visitor(scripting::PostFieldVisitor::Mode::Set, key, std::move(value), false);
            s.reflect(visitor);
        };
        scripting::PostValue yes;
        yes.type = scripting::PostValue::Type::Bool;
        yes.flag = true;
        set("species_zarza", yes);
        scripting::PostValue two;
        two.type = scripting::PostValue::Type::Number;
        two.number = 2.0;
        set("species_zarza_amount", two);
        check(s.mix == GrassMix::Species && s.species[at(PlantKind::Bramble)] == foliage::GrassSpecies{true, 2.0f, 1.0f} &&
                  s.species[at(PlantKind::TallGrass)].on,
              "desde un guion con setField, igual");
        scripting::PostValue forest;
        forest.type = scripting::PostValue::Type::Text;
        forest.text = "Bosque";
        set("species_preset", forest);
        check(s.species == foliage::grassPreset(GrassPreset::Forest), "species_preset prepara la mezcla entera");
        // Un script de C++ manda el componente entero con ese campo cambiado.
        const auto send = [&world](const ecs::Entity& e, const std::string& field) {
            std::string whole = ecs::componentToJson(world, e, "Grass");
            const std::size_t open = whole.find('{');
            const std::size_t old = whole.find(field.substr(0, field.find(':')) + ":");
            if (old != std::string::npos) {
                whole.replace(old, whole.find_first_of(",}", old) - old, field);
            } else {
                whole.insert(open + 1, field + ",");
            }
            std::string problem;
            return ecs::componentFromJson(world, e, "Grass", whole, &problem);
        };
        const ecs::Entity by_sdk = grassTerrain(world, R"({"plants_mix":"Prado","plant_density":3.0})");
        const foliage::Grass& k = by_sdk.get<foliage::Grass>();
        check(send(by_sdk, "\"species_boj\":true") && k.species[at(PlantKind::Boxwood)].on && k.species[at(PlantKind::TallGrass)].on,
              "desde un script de C++, igual");
        check(send(by_sdk, "\"species_preset\":\"Bosque\"") && k.species == foliage::grassPreset(GrassPreset::Forest),
              "y la mezcla entera tambien, aunque ya estuviera por especies");
        check(send(by_sdk, "\"species_boj\":true") && send(by_sdk, "\"species_boj_amount\":2.5") &&
                  k.species[at(PlantKind::Boxwood)] == foliage::GrassSpecies{true, 2.5f, 1.0f} && k.species[at(PlantKind::Bracken)].on,
              "y otra encima de la mezcla, con su cantidad");
        std::string problem;
        check(ecs::componentFromJson(world, by_sdk, "Grass", R"({"species_preset":"Pradera","species_zarza":true})", &problem) &&
                  k.species[at(PlantKind::Bramble)].on && k.species[at(PlantKind::Daisy)].on && !k.species[at(PlantKind::Bracken)].on,
              "por MCP, una mezcla y una especie a la vez");
        check(ecs::componentFromJson(world, by_sdk, "Grass", R"({"species_preset":"matorral mediterraneo"})", &problem) &&
                  k.species == foliage::grassPreset(GrassPreset::Mediterranean),
              "la mezcla vale sin acentos ni mayusculas");
        scripting::PostValue mix;
        mix.type = scripting::PostValue::Type::Text;
        mix.text = "Por especies";
        const ecs::Entity plain = grassTerrain(world, R"({"plants_mix":"Ribera","plant_density":2.0})");
        scripting::PostFieldVisitor visitor(scripting::PostFieldVisitor::Mode::Set, "plants_mix", mix, false);
        plain.get<foliage::Grass>().reflect(visitor);
        check(plain.get<foliage::Grass>().mix == GrassMix::Species && plain.get<foliage::Grass>().speciesState(PlantKind::Rush).on,
              "pasar a Por especies conserva las de la mezcla");
    }

    // --- Nombres ---
    {
        bool order = true;
        std::array<int, asset::kPlantKindCount> seen{};
        for (const PlantKind kind : foliage::grassSpeciesOrder()) ++seen[at(kind)];
        for (const int n : seen) order = order && n == 1;
        check(order, "el Inspector ensena cada especie una vez");

        // Como la pide el Inspector: por el registro, con sus filas y sus botones.
        struct Rows final : ecs::PropertyVisitor {
            int rows = 0;
            int buttons = 0;
            bool wantsAllFields() const override { return false; }
            bool field(const ecs::Meta&, float&, const ecs::FloatRange&) override { return false; }
            bool field(const ecs::Meta&, int&, int, int) override { return false; }
            bool field(const ecs::Meta&, bool&) override { return false; }
            bool field(const ecs::Meta&, std::string&) override { return false; }
            bool field(const ecs::Meta&, Vec3&, ecs::Vec3Kind) override { return false; }
            bool field(const ecs::Meta&, core::Vec2&, float) override { return false; }
            bool enumeration(const ecs::Meta&, int&, std::span<const char* const>) override { return false; }
            bool asset(const ecs::Meta&, assets::AssetRef&, assets::AssetType) override { return false; }
            bool choices(const ecs::Meta&, int&, std::span<const char* const>) override { return ++buttons < 0; }
            bool toggleRow(const ecs::Meta&, bool& on, const ecs::Meta&, float&, const ecs::FloatRange&, const ecs::Meta&, float&,
                           const ecs::FloatRange&) override {
                ++rows;
                if (rows == 1) on = !on;
                return rows == 1;
            }
        } inspector;
        ecs::World world;
        const ecs::Entity ground = grassTerrain(world, R"({"plants_mix":"Prado"})");
        const ecs::ComponentType* type = ecs::ComponentRegistry::instance().find("Grass");
        const bool changed = type != nullptr && type->reflect(world, ground.handle(), inspector);
        check(changed && inspector.rows == asset::kPlantKindCount && inspector.buttons == 1 &&
                  ground.get<foliage::Grass>().mix == GrassMix::Species,
              "en una fila cada una y las mezclas en botones; al tocar una casilla, pasa a Por especies");
        bool found = true;
        for (int i = 0; i < asset::kPlantKindCount; ++i) {
            const auto kind = static_cast<PlantKind>(i);
            found = found && foliage::findGrassSpecies(foliage::grassSpeciesInfo(kind).key) == kind &&
                    foliage::findGrassSpecies(foliage::grassSpeciesInfo(kind).label) == kind &&
                    foliage::findGrassSpecies(asset::plantKindName(kind)) == kind;
        }
        check(found, "y se encuentran por su clave y por su nombre");
        check(foliage::findGrassSpecies("CA\u00d1A (CARRIZO)") == PlantKind::Reed && !foliage::findGrassSpecies("palmera"),
              "sin distinguir mayusculas ni acentos");
        check(foliage::findGrassPreset("montana") == GrassPreset::Mountain && foliage::findGrassPreset("Monta\u00f1a") == GrassPreset::Mountain &&
                  foliage::findGrassPreset("matorral mediterraneo") == GrassPreset::Mediterranean && !foliage::findGrassPreset("desierto"),
              "las mezclas, tambien");
    }

    // --- Las mallas ---
    {
        bool shapes = true;
        bool lighter = true;
        bool fits = true;
        std::size_t bytes = 0;
        for (int k = 0; k < asset::kPlantKindCount; ++k) {
            const auto kind = static_cast<PlantKind>(k);
            for (int variant = 0; variant < asset::kPlantVariants; ++variant) {
                std::size_t last = ~std::size_t{0};
                for (int lod = 0; lod < asset::plantLods(kind); ++lod) {
                    const asset::PlantMeshData mesh = asset::buildPlant(kind, variant, lod);
                    bytes += mesh.vertices.size() * sizeof(asset::PlantVertex) + mesh.indices.size() * sizeof(std::uint16_t);
                    bool good = !mesh.indices.empty() && mesh.indices.size() % 3 == 0 && mesh.vertices.size() <= 65536;
                    for (const std::uint16_t i : mesh.indices) good = good && i < mesh.vertices.size();
                    for (const asset::PlantVertex& v : mesh.vertices) good = good && std::isfinite(v.px + v.py + v.pz);
                    shapes = shapes && good;
                    lighter = lighter && mesh.indices.size() < last;
                    last = mesh.indices.size();
                    // (A tamano 1, sin lo que varia cada una: los arbustos caben en su celda.)
                    fits = fits && mesh.height < 3.0f && mesh.radius < 2.1f;
                }
            }
        }
        check(shapes, "las mallas de las 37 especies, en sus formas y niveles, estan bien");
        check(lighter, "cada nivel lejano es mas ligero que el anterior");
        check(fits, "y ninguna se sale de lo que ocupa");
        std::printf("  (todas a la vez: %.1f MB; en la GPU solo las que se usan)\n", static_cast<double>(bytes) / 1048576.0);
        check(bytes < 60u * 1048576u, "todas juntas, menos de 60 MB");
    }
}
