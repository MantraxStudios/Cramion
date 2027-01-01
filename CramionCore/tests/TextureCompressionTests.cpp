// Pruebas de la compresion de texturas (solo CramionFX, sin GPU):
//
//   - Color opaco -> BC1 (la mitad que BC7) casi igual a la original.
//   - Normal maps, texturas con alfa y las de uso desconocido -> BC7.
//   - Los mips del color se promedian en espacio lineal.
//   - Claves portables (el juego exportado): la misma con otra carpeta del
//     proyecto, y la cache de solo lectura no escribe nada nuevo.
//   - Los mips que pide cada modelo (TextureDetail.h): ni uno menos de los que
//     muestrea la GPU.
//   - prepareExportTexture deja la textura en la cache del editor y devuelve
//     la clave que buscara el juego.
//   - Leer una textura sin sus mips grandes da lo mismo que leerla entera y quitarselos.

#include <CramionFX/asset/Dds.h>
#include <CramionFX/asset/ImageFile.h>
#include <CramionFX/asset/Model.h>
#include <CramionFX/asset/TextureCompression.h>
#include <CramionFX/asset/TextureDetail.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  OK    " : "  FALLO ") << what << "\n";
    if (!ok) ++g_failures;
}

using namespace cramion;

asset::ImageRgba8 gradient(std::uint32_t size, std::uint8_t alpha) {
    asset::ImageRgba8 image{};
    image.width = image.height = size;
    image.pixels.assign(static_cast<std::size_t>(size) * size * 4u, alpha);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            std::uint8_t* p = &image.pixels[(static_cast<std::size_t>(y) * size + x) * 4];
            p[0] = static_cast<std::uint8_t>(x * 255 / (size - 1));
            p[1] = static_cast<std::uint8_t>(y * 255 / (size - 1));
            p[2] = static_cast<std::uint8_t>((x + y) * 255 / (2 * (size - 1)));
        }
    }
    return image;
}

// Un normal map de bultos suaves (azulado, R y G alrededor de 128).
asset::ImageRgba8 bumps(std::uint32_t size) {
    asset::ImageRgba8 image{};
    image.width = image.height = size;
    image.pixels.assign(static_cast<std::size_t>(size) * size * 4u, 255);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const float nx = 0.4f * std::sin(static_cast<float>(x) * 0.2f);
            const float ny = 0.4f * std::cos(static_cast<float>(y) * 0.15f);
            const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
            std::uint8_t* p = &image.pixels[(static_cast<std::size_t>(y) * size + x) * 4];
            p[0] = static_cast<std::uint8_t>(std::lround((nx * 0.5f + 0.5f) * 255.0f));
            p[1] = static_cast<std::uint8_t>(std::lround((ny * 0.5f + 0.5f) * 255.0f));
            p[2] = static_cast<std::uint8_t>(std::lround((nz * 0.5f + 0.5f) * 255.0f));
        }
    }
    return image;
}

double psnr(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, bool rgb_only) {
    if (a.size() != b.size() || a.empty()) return 0.0;
    double error = 0.0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (rgb_only && i % 4 == 3) continue;
        const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
        error += d * d;
        ++count;
    }
    const double mse = error / static_cast<double>(count);
    return mse > 0.0 ? 10.0 * std::log10(255.0 * 255.0 / mse) : 99.0;
}

// Decodifica (y comprime con la cache activa) una textura de un archivo como
// la usaria un material con ese uso.
asset::TextureData load(const std::filesystem::path& file, asset::TextureUsage usage) {
    asset::ModelData model{};
    model.indices = {0, 1, 2};
    model.vertices.resize(3);
    asset::TextureData texture{};
    texture.name = file.filename().string();
    texture.source_path = file.string();
    model.textures.push_back(texture);
    asset::MaterialData material{};
    if (usage == asset::TextureUsage::Color) material.albedo_texture = 0;
    if (usage == asset::TextureUsage::Normal) material.normal_texture = 0;
    if (usage == asset::TextureUsage::Data) material.metallic_roughness_texture = 0;
    model.materials.push_back(material);
    asset::finalizeModel(model, "prueba");
    return model.textures[0];
}

std::size_t ddsCount(const std::filesystem::path& folder) {
    std::size_t n = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        n += it->path().extension() == ".dds" ? 1 : 0;
    }
    return n;
}

// Un cuadrado de `side` m partido en `cells` x `cells`, con `repeat` vueltas de
// la textura de lado a lado y `materials` materiales en franjas.
asset::ModelData quad(float side, float repeat, int cells = 8, std::uint32_t texture_side = 2048) {
    asset::ModelData model;
    model.name = "Pared";
    std::vector<asset::SkinnedVertex> vertices;
    std::vector<std::uint32_t> indices;
    for (int y = 0; y <= cells; ++y) {
        for (int x = 0; x <= cells; ++x) {
            asset::SkinnedVertex v{};
            const float u = static_cast<float>(x) / static_cast<float>(cells);
            const float w = static_cast<float>(y) / static_cast<float>(cells);
            v.position = core::Vec3{(u - 0.5f) * side, (w - 0.5f) * side, 0.0f};
            v.normal = core::Vec3{0.0f, 0.0f, 1.0f};
            v.uv = core::Vec2{u * repeat, w * repeat};
            vertices.push_back(v);
        }
    }
    const auto row = static_cast<std::uint32_t>(cells + 1);
    for (std::uint32_t y = 0; y < static_cast<std::uint32_t>(cells); ++y) {
        for (std::uint32_t x = 0; x < static_cast<std::uint32_t>(cells); ++x) {
            const std::uint32_t i = y * row + x;
            for (const std::uint32_t k : {i, i + 1, i + row, i + 1, i + row + 1, i + row}) indices.push_back(k);
        }
    }
    asset::SubMesh submesh{};
    submesh.index_count = static_cast<std::uint32_t>(indices.size());
    model.vertices = vertices;
    model.indices = indices;
    model.submeshes = {submesh};
    asset::TextureData texture;
    texture.width = texture.height = texture_side;
    model.textures = {texture};
    asset::MaterialData material;
    material.albedo_texture = 0;
    model.materials = {material};
    return model;
}

std::vector<asset::TextureSize> sizesOf(const asset::ModelData& model) {
    std::vector<asset::TextureSize> sizes;
    for (const asset::TextureData& texture : model.textures) sizes.push_back(asset::textureSize(texture));
    return sizes;
}

void testTextureDetail() {
    std::cout << "Mips que pide cada modelo: texeles contra pixeles\n";
    // 2048 texeles en 2 m = 1024 por metro; el radio de la caja es 1,414 m.
    const asset::ModelData wall = quad(2.0f, 1.0f);
    const asset::TextureDetail detail = asset::textureDetail(wall, sizesOf(wall));
    check(std::fabs(detail.texels / detail.radius - 1024.0f) < 2.0f, "2048 px en 2 m: 1024 texeles por metro");
    const asset::ModelData tiled = quad(2.0f, 4.0f);
    check(std::fabs(asset::textureDetail(tiled, sizesOf(tiled)).texels / detail.texels - 4.0f) < 0.02f,
          "repetida 4 veces, 4 veces mas texeles");
    asset::ModelData tiling = quad(2.0f, 1.0f);
    tiling.materials[0].uv_scale = core::Vec2{4.0f, 4.0f};
    check(std::fabs(asset::textureDetail(tiling, sizesOf(tiling)).texels / detail.texels - 4.0f) < 0.02f,
          "y con el tiling del material, igual");
    // La misma malla en centimetros: los mismos texeles en su radio.
    asset::ModelData centimeters = quad(200.0f, 1.0f);
    check(std::fabs(asset::textureDetail(centimeters, sizesOf(centimeters)).texels / detail.texels - 1.0f) < 0.01f,
          "no depende de las unidades del modelo");

    // El mip que elige la GPU, a la misma distancia: nunca se quita uno que use.
    bool never_blurry = true;
    bool saves = false;
    for (float distance = 0.5f; distance < 300.0f; distance *= 1.07f) {
        const float pixels_per_meter = 935.0f / distance;  // 1080p, 60 grados
        const int lod = asset::textureLodFor(detail.texels, detail.radius * pixels_per_meter);
        const float gpu = std::max(std::log2(1024.0f / pixels_per_meter), 0.0f);
        never_blurry = never_blurry && static_cast<float>(lod) <= gpu + 1e-3f;
        saves = saves || (lod >= 3 && static_cast<float>(lod) > gpu - 1.0f);
    }
    check(never_blurry, "a ninguna distancia le falta el mip que muestrea la GPU");
    check(saves, "y de lejos se quitan los que sobran");

    // El caso que se veia mal: un personaje (atlas de 2K sobre 1,8 m) a 4 m con
    // DLSS Rendimiento en 1080p. Antes media 109 pixeles internos: un cuarto.
    {
        const float need = 1.0f * 874.0f / (4.0f - 1.0f);  // salida 1009 px de alto
        const float texels = 900.0f;                       // ~900 texeles por metro
        check(asset::textureLodFor(texels, need) <= 1, "un personaje a 4 m no baja de la mitad (antes, un cuarto)");
        check(asset::textureLodFor(texels, 874.0f / 1.2f) == 0, "y a 2 m, entera");
    }
    // Una taza de 10 cm con una textura de 2K, a medio metro.
    {
        const asset::ModelData cup = quad(0.1f, 1.0f);
        const asset::TextureDetail d = asset::textureDetail(cup, sizesOf(cup));
        const int lod = asset::textureLodFor(d.texels, d.radius * 935.0f / 0.45f);
        check(lod == 3 && 0.1f * 935.0f / 0.45f < 2048.0f / 8.0f, "un objeto pequeno, los mips que caben en sus pixeles");
    }

    // Texturas de distinto tamano en la misma malla: cada una pierde las suyas.
    asset::ModelData mixed = quad(2.0f, 1.0f, 8, 4096);
    asset::TextureData small;
    small.width = small.height = 512;
    mixed.textures.push_back(small);
    mixed.materials[0].normal_texture = 1;
    const asset::TextureDetail both = asset::textureDetail(mixed, sizesOf(mixed));
    check(both.keep[0] == 0 && both.keep[1] == 3 && both.level(0, 3) == 3 && both.level(1, 3) == 0 && both.level(1, 5) == 2,
          "una de 512 junto a una de 4K empieza a perder mips 3 niveles despues");
    // Una paleta (toda la UV en un punto) no se toca: con menos mips se mezclan sus colores.
    asset::ModelData palette = quad(2.0f, 0.0f, 8, 64);
    const asset::TextureDetail flat = asset::textureDetail(palette, sizesOf(palette));
    check(flat.texels == 0.0f && asset::textureLodFor(flat.texels, 1.0f) == 0, "una paleta de colores siempre va entera");
    // Un par de triangulos con la UV muy estirada no obligan a guardarla entera.
    asset::ModelData stretched = quad(2.0f, 1.0f);
    std::vector<asset::SkinnedVertex> vertices = stretched.vertices.get();
    vertices[0].uv = vertices[1].uv;
    stretched.vertices = vertices;
    check(std::fabs(asset::textureDetail(stretched, sizesOf(stretched)).texels / detail.texels - 1.0f) < 0.05f,
          "un triangulo estirado no cambia la cuenta");
    // Un .crshader pone sus propias UV: no se sabe, como mucho lo de siempre.
    asset::ModelData custom = quad(2.0f, 40.0f);
    custom.materials[0].surface_shader = 0;
    check(asset::textureLodFor(asset::textureDetail(custom, sizesOf(custom)).texels, 401.0f) == 0,
          "con un shader propio, entera desde 400 pixeles");

    // La caja: una pared de 100 m de la que se esta a 30 no se tiene encima.
    const core::Mat4 at = core::translate(core::Vec3{0.0f, 0.0f, -30.0f});
    check(std::fabs(asset::boxSurfaceDistance(at, core::Vec3{-50.0f, 0.0f, -0.5f}, core::Vec3{50.0f, 6.0f, 0.5f},
                                              core::Vec3{0.0f, 1.7f, 0.0f}) - 29.5f) < 1e-3f,
          "la distancia a una pared larga es a su cara, no a su esfera");
    check(asset::boxSurfaceDistance(core::Mat4::identity(), core::Vec3{-1.0f}, core::Vec3{1.0f}, core::Vec3{0.5f}) == 0.0f,
          "dentro de la caja, cero");

    // Con la VRAM justa cede mas lo pequeno.
    check(asset::textureLodShare(0.02f) == 1.0f && asset::textureLodShare(1.0f) < 0.34f &&
              asset::textureLodShare(0.3f) < asset::textureLodShare(0.15f),
          "sin memoria, lo pequeno en pantalla cede entero y lo de delante un tercio");
}

}  // namespace

int main() {
    testTextureDetail();
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "cramion_texture_tests";
    std::filesystem::remove_all(root);
    const std::filesystem::path assets = root / "Proyecto" / "Assets";
    const std::filesystem::path cache = root / "Proyecto" / "Library" / "Cache" / "Textures";
    std::filesystem::create_directories(assets / "Texturas");

    const asset::ImageRgba8 color = gradient(256, 255);
    const asset::ImageRgba8 cutout = [&] {
        asset::ImageRgba8 image = gradient(256, 255);
        for (std::size_t i = 3; i < image.pixels.size(); i += 16) image.pixels[i] = 0;  // recortes
        return image;
    }();
    const asset::ImageRgba8 normal = bumps(256);
    check(asset::saveImagePng(assets / "Texturas" / "Piedra_Albedo.png", color), "escribe el albedo");
    check(asset::saveImagePng(assets / "Texturas" / "Hojas.png", cutout), "escribe la textura con recortes");
    check(asset::saveImagePng(assets / "Texturas" / "Piedra_Normal.png", normal), "escribe el normal map");

    asset::setTextureCacheFolder(cache);

    std::cout << "Formatos por uso\n";
    const asset::TextureData albedo = load(assets / "Texturas" / "Piedra_Albedo.png", asset::TextureUsage::Color);
    check(albedo.format == asset::TextureFormat::Bc1 && albedo.mip_levels == 9, "color opaco: BC1 con sus 9 mips");
    {
        std::size_t bc7 = 0;
        for (std::uint32_t w = 256;; w /= 2) {
            bc7 += asset::mipByteSize(asset::TextureFormat::Bc7, w, w);
            if (w == 1) break;
        }
        check(albedo.pixels.size() * 2 == bc7, "BC1 ocupa la mitad que BC7 (1/8 de RGBA8)");
    }
    {
        const double p = psnr(asset::decodeBlockCompressed(albedo), color.pixels, true);
        std::cout << "  BC1: PSNR " << p << " dB\n";
        check(p > 35.0, "BC1 casi igual a la original (PSNR > 35 dB)");
    }
    check(albedo.alpha == 0, "BC1 opaca: sin alfa");

    const asset::TextureData leaves = load(assets / "Texturas" / "Hojas.png", asset::TextureUsage::Color);
    check(leaves.format == asset::TextureFormat::Bc7 && leaves.alpha == 1, "color con recortes: BC7 y marcada con alfa");

    const asset::TextureData nrm = load(assets / "Texturas" / "Piedra_Normal.png", asset::TextureUsage::Normal);
    check(nrm.format == asset::TextureFormat::Bc7, "normal map: BC7");
    const asset::TextureData guessed = load(assets / "Texturas" / "Piedra_Normal.png", asset::TextureUsage::Unknown);
    check(guessed.format == asset::TextureFormat::Bc7, "uso desconocido: BC7");
    const asset::TextureData data = load(assets / "Texturas" / "Piedra_Albedo.png", asset::TextureUsage::Data);
    check(data.format == asset::TextureFormat::Bc1, "datos opacos: BC1");

    // El ultimo mip del color sale en lineal: un tablero blanco y negro da un
    // gris de ~188 (en sRGB), no 128.
    {
        asset::ImageRgba8 checker{};
        checker.width = checker.height = 64;
        checker.pixels.assign(64u * 64u * 4u, 255);
        for (std::uint32_t i = 0; i < 64u * 64u; ++i) {
            const std::uint8_t v = ((i % 64) + (i / 64)) % 2 == 0 ? 255 : 0;
            checker.pixels[i * 4] = checker.pixels[i * 4 + 1] = checker.pixels[i * 4 + 2] = v;
        }
        check(asset::saveImagePng(assets / "Texturas" / "Tablero.png", checker), "escribe el tablero");
        asset::TextureData t = load(assets / "Texturas" / "Tablero.png", asset::TextureUsage::Color);
        asset::TextureData last = t;
        // Mip de 4x4 (el bloque 3): offset de los niveles anteriores.
        std::size_t offset = 0;
        std::uint32_t w = t.width;
        for (int level = 0; level < 4; ++level) {
            offset += asset::mipByteSize(t.format, w, w);
            w /= 2;
        }
        last.width = last.height = w;
        last.mip_levels = 1;
        last.pixels.assign(t.pixels.begin() + static_cast<std::ptrdiff_t>(offset),
                           t.pixels.begin() + static_cast<std::ptrdiff_t>(offset + asset::mipByteSize(t.format, w, w)));
        const std::vector<std::uint8_t> rgba = asset::decodeBlockCompressed(last);
        const int grey = rgba.empty() ? 0 : rgba[0];
        std::cout << "  gris del mip de " << w << "x" << w << ": " << grey << "\n";
        check(grey > 170 && grey < 205, "los mips del color se promedian en lineal");
    }

    std::cout << "Leer solo los mips que hacen falta\n";
    {
        asset::ImageRgba8 wide{};  // no cuadrada: el lado corto es el que manda
        wide.width = 512;
        wide.height = 128;
        wide.pixels.assign(512u * 128u * 4u, 255);
        for (std::size_t i = 0; i < wide.pixels.size(); i += 4) wide.pixels[i] = static_cast<std::uint8_t>(i / 4 % 512 / 2);
        check(asset::saveImagePng(assets / "Texturas" / "Banda.png", wide), "escribe una no cuadrada");
        const auto check_tails = [&](const char* name, asset::TextureUsage usage, std::uint32_t most, const std::string& what) {
            asset::setMaxTextureSize(most);
            asset::TextureData lazy{};
            lazy.name = name;
            lazy.source_path = (assets / "Texturas" / name).string();
            lazy.usage = usage;
            asset::TextureData whole;
            bool ok = asset::resolveLazyTexture(lazy, whole) && whole.mip_levels > 1;
            int most_skipped = 0;
            for (int skip = 0; ok && skip <= 6; ++skip) {
                asset::TextureTail tail;
                tail.skip = skip;
                asset::TextureData part;
                ok = asset::resolveLazyTexture(lazy, part, &tail);
                std::size_t start = 0;
                std::uint32_t w = whole.width, h = whole.height, mips = whole.mip_levels;
                int skipped = 0;
                for (; skipped < skip && mips > 1 && std::min(w, h) >= 2 * asset::kMinTextureLodSide; ++skipped, --mips) {
                    start += asset::mipByteSize(whole.format, w, h);
                    w = std::max(w / 2, 1u);
                    h = std::max(h / 2, 1u);
                }
                ok = ok && tail.skipped == skipped && tail.width == whole.width && tail.height == whole.height && part.width == w &&
                     part.height == h && part.mip_levels == mips && part.format == whole.format && part.alpha == whole.alpha &&
                     part.pixels == std::vector<std::uint8_t>(whole.pixels.begin() + static_cast<std::ptrdiff_t>(start), whole.pixels.end());
                most_skipped = std::max(most_skipped, skipped);
            }
            asset::setMaxTextureSize(0);
            check(ok && most_skipped > 0, what + " (hasta " + std::to_string(most_skipped) + " mips menos)");
        };
        check_tails("Piedra_Albedo.png", asset::TextureUsage::Color, 0, "BC1: lo mismo que quitarselos a la entera");
        check_tails("Hojas.png", asset::TextureUsage::Color, 0, "BC7 con alfa");
        check_tails("Banda.png", asset::TextureUsage::Color, 0, "no cuadrada");
        check_tails("Piedra_Albedo.png", asset::TextureUsage::Color, 128, "con el tamano maximo de la calidad");
    }

    std::cout << "Exportar y claves portables\n";
    asset::TextureData lazy{};
    lazy.name = "Piedra_Albedo.png";
    lazy.source_path = (assets / "Texturas" / "Piedra_Albedo.png").string();
    lazy.usage = asset::TextureUsage::Color;
    std::filesystem::path dds;
    const std::uint64_t key = asset::prepareExportTexture(lazy, assets, dds);
    check(key != 0 && std::filesystem::exists(dds), "prepareExportTexture: clave y .dds de la cache");

    // El "juego": el proyecto copiado a otra carpeta (otras fechas) con la
    // cache del paquete en TextureCache/<clave>.dds.
    const std::filesystem::path game = root / "Juego";
    std::filesystem::create_directories(game / "Assets" / "Texturas");
    std::filesystem::create_directories(game / "TextureCache");
    std::filesystem::copy_file(assets / "Texturas" / "Piedra_Albedo.png", game / "Assets" / "Texturas" / "Piedra_Albedo.png");
    std::filesystem::copy_file(assets / "Texturas" / "Hojas.png", game / "Assets" / "Texturas" / "Hojas.png");
    char name[40];
    std::snprintf(name, sizeof(name), "%016llx.dds", static_cast<unsigned long long>(key));
    std::filesystem::copy_file(dds, game / "TextureCache" / name);

    asset::setTextureCacheFolder(game / "TextureCache");
    asset::setTexturePortableKeys(game / "Assets");
    check(!asset::textureCacheWritable(), "la cache del juego es de solo lectura");
    const asset::TextureData in_game = load(game / "Assets" / "Texturas" / "Piedra_Albedo.png", asset::TextureUsage::Color);
    check(in_game.format == asset::TextureFormat::Bc1 && in_game.pixels == albedo.pixels,
          "el juego encuentra la textura comprimida con la clave portable");
    const asset::TextureData missing = load(game / "Assets" / "Texturas" / "Hojas.png", asset::TextureUsage::Color);
    check(missing.format == asset::TextureFormat::Rgba8 && ddsCount(game / "TextureCache") == 1,
          "lo que no esta en la cache del juego se queda en RGBA8 y no se escribe nada");
    asset::setTexturePortableKeys({});
    asset::setTextureCacheFolder({});

    std::filesystem::remove_all(root);
    std::cout << (g_failures == 0 ? "TODO OK" : std::to_string(g_failures) + " FALLOS") << "\n";
    return g_failures == 0 ? 0 : 1;
}
