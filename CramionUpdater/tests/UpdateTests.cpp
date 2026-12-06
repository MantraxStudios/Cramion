// Prueba de consola del actualizador: versiones, feed (formato de GitHub),
// notas, descarga desde un feed local, zip (carpeta de primer nivel, rutas
// peligrosas, CRC), instalacion con vuelta atras, ajustes y reopen.json.
// Seguridad (ROADMAP 3.5): Ed25519 con los vectores del RFC 8032, firma mala,
// SHA-256 obligatorio, solo HTTPS y Authenticode.
//
//   CramionUpdateTests.exe            todo sin conexion
//   CramionUpdateTests.exe --online   ademas consulta GitHub de verdad

#include <CramionUpdater/Signature.h>
#include <CramionUpdater/Update.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winerror.h>  // TRUST_E_*, CERT_E_* (classifyAuthenticode)
#else
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace cramion;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  OK    " : "  FALLO ") << what << "\n";
    if (!ok) ++g_failures;
}

std::string readAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void writeAll(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

// Zip minimo sin comprimir (metodo 0) para los casos raros.
std::uint32_t crc32(const std::string& s) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const unsigned char c : s) {
        crc ^= c;
        for (int k = 0; k < 8; ++k) crc = (crc & 1u) ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
    }
    return crc ^ 0xFFFFFFFFu;
}

void put16(std::string& out, std::uint32_t v) {
    out += static_cast<char>(v & 0xFF);
    out += static_cast<char>((v >> 8) & 0xFF);
}
void put32(std::string& out, std::uint32_t v) {
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

void writeStoredZip(const fs::path& path, const std::vector<std::pair<std::string, std::string>>& files, bool bad_crc = false) {
    std::string zip;
    std::string central;
    for (const auto& [name, data] : files) {
        const std::uint32_t offset = static_cast<std::uint32_t>(zip.size());
        const std::uint32_t crc = crc32(data) ^ (bad_crc ? 1u : 0u);
        put32(zip, 0x04034b50u);
        put16(zip, 20);
        put16(zip, 0);
        put16(zip, 0);  // metodo 0
        put16(zip, 0);
        put16(zip, 0);
        put32(zip, crc);
        put32(zip, static_cast<std::uint32_t>(data.size()));
        put32(zip, static_cast<std::uint32_t>(data.size()));
        put16(zip, static_cast<std::uint32_t>(name.size()));
        put16(zip, 0);
        zip += name;
        zip += data;
        put32(central, 0x02014b50u);
        put16(central, 20);
        put16(central, 20);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, crc);
        put32(central, static_cast<std::uint32_t>(data.size()));
        put32(central, static_cast<std::uint32_t>(data.size()));
        put16(central, static_cast<std::uint32_t>(name.size()));
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put16(central, 0);
        put32(central, 0);
        put32(central, offset);
        central += name;
    }
    const std::uint32_t cd_offset = static_cast<std::uint32_t>(zip.size());
    zip += central;
    put32(zip, 0x06054b50u);
    put16(zip, 0);
    put16(zip, 0);
    put16(zip, static_cast<std::uint32_t>(files.size()));
    put16(zip, static_cast<std::uint32_t>(files.size()));
    put32(zip, static_cast<std::uint32_t>(central.size()));
    put32(zip, cd_offset);
    put16(zip, 0);
    writeAll(path, zip);
}

std::string fileUrl(const fs::path& path) {
    std::string s = update::narrow(path.wstring());
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
#if defined(_WIN32)
    std::string out = "file:///";
#else
    std::string out = "file://";  // la ruta ya empieza por /
#endif
    for (const char c : s) {
        if (c == ' ') out += "%20";
        else out += c;
    }
    return out;
}

// El nombre del paquete depende de la plataforma (Cramion-linux64.zip en
// Linux): los JSON de prueba se escriben con el de Windows y se cambia aqui.
std::string pkg(std::string text) {
    const std::string win = "Cramion-win64.zip";
    const std::string mine = update::kPackageAsset;
    for (std::size_t at = text.find(win); at != std::string::npos; at = text.find(win, at + mine.size())) {
        text.replace(at, win.size(), mine);
    }
    return text;
}

void setEnv(const char* name, const fs::path* value) {
#if defined(_WIN32)
    SetEnvironmentVariableW(update::widen(name).c_str(), value != nullptr ? value->c_str() : nullptr);
#else
    if (value != nullptr) {
        setenv(name, value->c_str(), 1);
    } else {
        unsetenv(name);
    }
#endif
}

unsigned long currentPid() {
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<unsigned long>(getpid());
#endif
}

std::vector<std::uint8_t> bytesOf(const std::string& hex) {
    std::vector<std::uint8_t> out(hex.size() / 2);
    if (!out.empty()) update::fromHex(hex, out.data(), out.size());
    return out;
}

template <std::size_t N>
std::array<std::uint8_t, N> arrayOf(const std::string& hex) {
    std::array<std::uint8_t, N> out{};
    update::fromHex(hex, out.data(), N);
    return out;
}

// Vectores del RFC 8032, seccion 7.1 (Ed25519): semilla, clave publica,
// mensaje y firma. TEST 1, 2, 3 y SHA(abc).
struct Rfc8032Vector {
    const char* name;
    const char* seed;
    const char* key;
    const char* message;
    const char* signature;
};
constexpr Rfc8032Vector kRfc8032[] = {
    {"TEST 1 (mensaje vacio)", "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
     "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"},
    {"TEST 2 (1 byte)", "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
     "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"},
    {"TEST 3 (2 bytes)", "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
     "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"},
    {"TEST SHA(abc) (64 bytes)", "833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42",
     "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
     "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
     "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b58909351fc9ac90b3ecfdfbc7c66431e0303dca179c138ac17ad9bef1177331a704"},
};

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
#endif
    const bool online = argc >= 2 && std::string(argv[1]) == "--online";
    const fs::path root = fs::temp_directory_path() / "cramion update tests";  // con espacio a proposito
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);
    // Ajustes y reopen.json en la carpeta de la prueba, no en %LOCALAPPDATA%.
    const fs::path data_dir = root / "data";
    setEnv("CRAMION_UPDATE_DATA", &data_dir);
    setEnv("CRAMION_UPDATE_FEED", nullptr);

    std::cout << "Versiones\n";
    {
        using update::Version;
        check(Version::parse("v0.6.1") == Version{0, 6, 1, true}, "v0.6.1 se lee");
        check(Version::parse("Cramion Engine v1.2").valid && Version::parse("Cramion Engine v1.2").minor == 2, "sin parche");
        check(Version::parse("0.10.0") > Version::parse("0.9.9"), "0.10.0 > 0.9.9 (numerico, no texto)");
        check(Version::parse("1.0.0") > Version::parse("0.99.99"), "1.0.0 > 0.99.99");
        check(!Version::parse("sin numero").valid, "texto sin version no vale");
        check(update::currentVersion() == Version::parse(CRAMION_VERSION_STRING), "version actual = la del proyecto");

        // Versiones previas (canal beta), como semver.
        const Version b1 = Version::parse("v0.7.0-beta.1"), b2 = Version::parse("v0.7.0-beta.2"),
                      b10 = Version::parse("0.7.0-beta.10"), final7 = Version::parse("0.7.0"), a1 = Version::parse("0.7.0-alpha.3");
        check(b1.pre == "beta.1" && b1.str() == "0.7.0-beta.1", "v0.7.0-beta.1 se lee con su sufijo");
        check(b1 < b2 && b2 < b10, "beta.1 < beta.2 < beta.10 (numerico)");
        check(b10 < final7, "la beta va antes que la estable 0.7.0");
        check(a1 < b1, "alpha < beta");
        check(Version::parse("0.6.2") < b1, "0.6.2 < 0.7.0-beta.1");
        check(Version::parse("Cramion 0.7.0 para Windows").pre.empty(), "texto despues de un espacio no es sufijo");
    }

    std::cout << "SHA-256\n";
    check(update::sha256Hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 de \"abc\"");
    check(update::sha256Hex("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 vacio");

    std::cout << "Ed25519 (RFC 8032)\n";
    for (const Rfc8032Vector& v : kRfc8032) {
        const auto seed = arrayOf<32>(v.seed);
        const auto key = arrayOf<32>(v.key);
        const auto expected = arrayOf<64>(v.signature);
        const std::vector<std::uint8_t> message = bytesOf(v.message);
        const std::string name = v.name;
        check(update::ed25519PublicKey(seed) == key, name + ": clave publica");
        const update::Ed25519Signature signature = update::ed25519Sign(seed, message.data(), message.size());
        check(signature == expected, name + ": firma identica a la del RFC");
        check(update::ed25519Verify(expected, key, message.data(), message.size()), name + ": la firma del RFC vale");
        // Por trozos (un byte cada vez) como el zip del actualizador.
        update::Ed25519Verifier streamed(expected, key);
        for (const std::uint8_t b : message) streamed.update(&b, 1);
        check(streamed.finish(), name + ": vale tambien por trozos");
        // Firma mala: un bit cambiado en R, en S o en el mensaje.
        update::Ed25519Signature bad_r = expected, bad_s = expected;
        bad_r[3] ^= 0x01;
        bad_s[40] ^= 0x80;
        check(!update::ed25519Verify(bad_r, key, message.data(), message.size()) &&
                  !update::ed25519Verify(bad_s, key, message.data(), message.size()),
              name + ": rechaza la firma con un bit cambiado");
        std::vector<std::uint8_t> other = message;
        other.push_back(0x00);
        update::Ed25519Verifier streamed_bad(expected, key);
        streamed_bad.update(other.data(), other.size());
        check(!update::ed25519Verify(expected, key, other.data(), other.size()) && !streamed_bad.finish(),
              name + ": rechaza el mensaje cambiado");
    }
    {
        // Firma con la clave de otro: no vale.
        const auto key2 = arrayOf<32>(kRfc8032[1].key);
        const auto sig1 = arrayOf<64>(kRfc8032[0].signature);
        check(!update::ed25519Verify(sig1, key2, nullptr, 0), "rechaza la firma de otra clave");
        // Texto del .sig y de la clave.
        update::Ed25519Signature parsed{};
        const std::string text = update::signatureText(sig1, "Cramion-win64.zip");
        check(text.size() == 128 + 2 + 17 + 1 && update::parseSignatureText(text, parsed) && parsed == sig1,
              "el .sig se escribe y se lee (\"<firma>  Cramion-win64.zip\")");
        check(!update::parseSignatureText("hola", parsed) && !update::parseSignatureText(std::string(127, 'a'), parsed),
              ".sig sin 128 cifras: no es una firma");
        update::Ed25519PublicKey key{};
        check(update::parsePublicKeyText(std::string("# comentario\n") + kRfc8032[0].key + "\n", key) &&
                  key == arrayOf<32>(kRfc8032[0].key),
              "clave publica en texto con comentarios");
        // Semillas al azar distintas y su par firma/comprobacion.
        update::Ed25519Seed a{}, b{};
        check(update::ed25519RandomSeed(a) && update::ed25519RandomSeed(b) && a != b, "semillas aleatorias distintas");
        const std::string msg = "Cramion 3.0";
        const auto sig = update::ed25519Sign(a, msg.data(), msg.size());
        check(update::ed25519Verify(sig, update::ed25519PublicKey(a), msg.data(), msg.size()) &&
                  !update::ed25519Verify(sig, update::ed25519PublicKey(b), msg.data(), msg.size()),
              "firma con una clave nueva: vale con la suya y no con otra");
    }

    std::cout << "Feed (formato de GitHub)\n";
    {
        const std::string github = pkg(R"({
            "tag_name": "v0.7.0", "name": "Cramion Engine v0.7.0",
            "html_url": "https://github.com/MantraxStudios/Cramion/releases/tag/v0.7.0",
            "published_at": "2026-10-02T10:00:00Z",
            "body": "# Cramion 0.7\n\n### Novedades\n- **Hub** nuevo con `Actualizaciones`\n  - sub [enlace](https://x)\ntexto\n",
            "assets": [
                {"name": "Cramion-win64.zip.sha256", "browser_download_url": "https://x/sha", "size": 64},
                {"name": "Cramion-win64.zip", "browser_download_url": "https://x/Cramion-win64.zip", "size": 16252928}
            ]})");
        update::Release r;
        std::string error;
        check(update::parseRelease(github, r, &error), "se lee la release");
        check(r.version == update::Version::parse("0.7.0"), "version 0.7.0");
        check(r.zip_url == pkg("https://x/Cramion-win64.zip") && r.zip_size == 16252928, std::string("elige ") + update::kPackageAsset);
        check(update::formatDate(r.published_at) == "02/10/2026", "fecha dd/mm/aaaa");
        const auto notes = update::parseNotes(r.notes);
        check(notes.size() == 6, "notas: 6 lineas (" + std::to_string(notes.size()) + ")");
        if (notes.size() == 6) {
            check(notes[0].kind == update::NoteLine::Kind::Heading && notes[0].level == 1 && notes[0].text == "Cramion 0.7", "titulo #");
            check(notes[2].kind == update::NoteLine::Kind::Heading && notes[2].level == 3, "titulo ###");
            check(notes[3].kind == update::NoteLine::Kind::Bullet && notes[3].text == "Hub nuevo con Actualizaciones",
                  "vineta sin ** ni ` (" + notes[3].text + ")");
            check(notes[4].level == 1 && notes[4].text == "sub enlace", "vineta anidada y enlace");
        }

        const std::string list = R"([
            {"tag_name": "v0.9.0", "draft": true},
            {"tag_name": "v0.8.0-beta", "prerelease": true},
            {"tag_name": "v0.7.1", "assets": []},
            {"tag_name": "v0.7.0"}])";
        check(update::parseRelease(list, r, &error) && r.version == update::Version::parse("0.7.1") && r.zip_url.empty(),
              "lista: la mas alta sin borradores ni previas, sin paquete");
        check(!update::parseRelease(R"({"message": "API rate limit exceeded"})", r, &error) &&
                  error.find("rate limit") != std::string::npos,
              "mensaje de error de GitHub");
        check(!update::parseRelease("<html>", r, &error), "respuesta que no es JSON");

        // Canal beta: la lista con la previa mas nueva.
        const std::string betas = pkg(R"([
            {"tag_name": "v0.9.0", "draft": true},
            {"tag_name": "v0.8.0-beta.2", "prerelease": true, "assets": [
                {"name": "Cramion-win64.zip", "browser_download_url": "https://x/b.zip", "size": 10,
                 "digest": "sha256:BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"}]},
            {"tag_name": "v0.7.1"}])");
        check(update::parseRelease(betas, r, &error, {}, true) && r.version == update::Version::parse("0.8.0-beta.2") && r.prerelease,
              "canal beta: elige la 0.8.0-beta.2");
        check(r.sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "lee el digest de GitHub (en minusculas)");
        check(update::parseRelease(betas, r, &error) && r.version == update::Version::parse("0.7.1") && !r.prerelease,
              "canal estable: se salta la beta");
        const std::string sidecar = pkg(R"({"tag_name": "v1.0.0", "assets": [
            {"name": "Cramion-win64.zip", "browser_download_url": "https://x/Cramion-win64.zip"},
            {"name": "Cramion-win64.zip.sha256", "browser_download_url": "https://x/Cramion-win64.zip.sha256"},
            {"name": "Cramion-win64.zip.sig", "browser_download_url": "https://x/Cramion-win64.zip.sig"}]})");
        check(update::parseRelease(sidecar, r, &error) && r.sha256.empty() && r.sha256_url == pkg("https://x/Cramion-win64.zip.sha256"),
              "encuentra el .sha256 publicado al lado");
        check(r.sig_url == pkg("https://x/Cramion-win64.zip.sig") && r.signature.empty(), "encuentra la firma .sig publicada al lado");
        check(update::parseRelease(R"({"version": "1.0.0", "zip_url": "x.zip", "signature": "abcd", "sig_url": "x.zip.sig"})", r,
                                   &error, "https://feed.test/latest.json") &&
                  r.signature == "abcd" && r.sig_url == "https://feed.test/x.zip.sig",
              "otros feeds: \"signature\" y \"sig_url\" (relativo al feed)");
#if !defined(_WIN32)
        // En Linux el paquete de Windows no se elige nunca.
        check(update::parseRelease(R"({"tag_name": "v1.0.0", "assets": [
            {"name": "Cramion-win64.zip", "browser_download_url": "https://x/Cramion-win64.zip"}]})", r, &error) &&
                  r.zip_url.empty(),
              "Linux: no elige Cramion-win64.zip");
#endif
    }

    std::cout << "Formatos\n";
    check(update::formatBytes(16252928) == "15,5 MB", "15,5 MB (" + update::formatBytes(16252928) + ")");
    check(update::formatBytes(2048) == "2 KB", "2 KB");

    std::cout << "Descarga desde un feed local y zip\n";
    const fs::path fixture = fs::path(CRAMION_UPDATE_FIXTURE);
    const fs::path feed_dir = root / "feed";
    fs::create_directories(feed_dir);
    const fs::path feed_zip = feed_dir / update::kPackageAsset;
    fs::copy_file(fixture / "Cramion-win64.zip", feed_zip);
    const std::uint64_t zip_size = fs::file_size(feed_zip);
    writeAll(feed_dir / "latest.json", pkg(R"({"tag_name": "v9.9.9", "body": "- prueba",
        "assets": [{"name": "Cramion-win64.zip", "browser_download_url": "Cramion-win64.zip", "size": )" +
                                           std::to_string(zip_size) + "}]}"));
    update::Release release;
    std::string error;
    check(update::fetchLatest(fileUrl(feed_dir / "latest.json"), release, &error), "feed file:/// con espacios: " + error);
    check(release.version == update::Version::parse("9.9.9"), "version 9.9.9 en el feed");
    check(fs::path(update::widen(release.zip_url)) == feed_zip, "zip relativo al feed");

    const fs::path zip = root / "downloads" / "Cramion-9.9.9-win64.zip";
    int calls = 0;
    std::uint64_t last_done = 0;
    check(update::downloadFile(release.zip_url, zip,
                               [&](std::uint64_t done, std::uint64_t total) {
                                   ++calls;
                                   last_done = done;
                                   return total == zip_size;
                               },
                               &error),
          "descarga: " + error);
    check(calls > 0 && last_done == zip_size && fs::file_size(zip) == zip_size, "progreso hasta el final");
    check(!fs::exists(zip.wstring() + L".part"), "sin .part al terminar");
    {
        const std::string real = update::sha256File(zip);
        bool verified = false;
        update::Release r = release;
        // Sin SHA-256 publicado ya no se instala (antes: sin verificar)...
        check(!update::verifyPackage(r, zip, &verified, &error) && !verified && error.find("SHA-256") != std::string::npos,
              "sin SHA-256 publicado: NO se instala");
        // ...salvo en el modo de desarrollo explicito.
        const fs::path one = "1";
        setEnv("CRAMION_UPDATE_DEV", &one);
        update::PackageCheck dev;
        check(update::developerMode() && update::verifyPackage(r, zip, dev, &error) && dev.developer && !dev.sha256,
              "modo de desarrollo (CRAMION_UPDATE_DEV=1): se instala sin SHA-256, avisando");
        setEnv("CRAMION_UPDATE_DEV", nullptr);
        {
            update::Settings s = update::loadSettings();
            s.dev_allow_unverified = true;
            update::saveSettings(s);
            check(update::developerMode(), "modo de desarrollo con update.json (dev_allow_unverified)");
            s.dev_allow_unverified = false;
            update::saveSettings(s);
            check(!update::developerMode(), "modo de desarrollo apagado por defecto");
        }
        r.sha256 = real;
        update::PackageCheck plain;
        check(update::verifyPackage(r, zip, &verified, &error) && verified, "SHA-256 correcto: verificado");
        check(update::verifyPackage(r, zip, plain, &error) && plain.sha256 && plain.unsigned_release && !plain.signature,
              "sin firma: vale con el SHA-256 y avisa (transicion)");
        r.sha256 = std::string(64, '0');
        check(!update::verifyPackage(r, zip, &verified, &error) && error.find("no coincide") != std::string::npos,
              "SHA-256 distinto: se rechaza");
        const fs::path sha_file = feed_dir / (std::string(update::kPackageAsset) + ".sha256");
        writeAll(sha_file, real + "  " + update::kPackageAsset + "\n");
        r.sha256.clear();
        r.sha256_url = update::narrow(sha_file.wstring());
        check(update::verifyPackage(r, zip, &verified, &error) && verified, "comprueba con el .sha256 de al lado");
        writeAll(sha_file, std::string(64, 'f') + "\n");
        check(!update::verifyPackage(r, zip, &verified, &error), ".sha256 de al lado que no coincide: se rechaza");

        std::cout << "Firma Ed25519 del paquete\n";
        // Una clave de prueba hace de clave del motor (la de verdad no esta
        // en el repositorio).
        update::Ed25519Seed seed{};
        update::ed25519RandomSeed(seed);
        update::setReleasePublicKeysForTesting({update::ed25519PublicKey(seed)});
        std::string zip_bytes = readAll(zip);
        const update::Ed25519Signature good = update::ed25519Sign(seed, zip_bytes.data(), zip_bytes.size());
        r = release;
        r.sha256 = real;
        const fs::path sig_file = feed_dir / (std::string(update::kPackageAsset) + ".sig");
        writeAll(sig_file, update::signatureText(good, update::kPackageAsset));
        r.sig_url = update::narrow(sig_file.wstring());
        update::PackageCheck signed_check;
        // (Primero la comprobacion y luego el texto: los argumentos de check()
        // se evaluan en cualquier orden.)
        const bool signed_ok = update::verifyPackage(r, zip, signed_check, &error) && signed_check.sha256 &&
                               signed_check.signature && !signed_check.unsigned_release;
        check(signed_ok, "firma .sig valida: verificado con SHA-256 y firma (" + signed_check.summary + ")");
        // Firma de otros bytes (o de otra clave): no se instala aunque el SHA-256 coincida.
        zip_bytes.back() ^= 0x01;
        writeAll(sig_file, update::signatureText(update::ed25519Sign(seed, zip_bytes.data(), zip_bytes.size()), "x"));
        const bool bad_rejected = !update::verifyPackage(r, zip, signed_check, &error) && error.find("firma") != std::string::npos;
        check(bad_rejected, "firma mala (de otros bytes): se rechaza (" + error + ")");
        zip_bytes.back() ^= 0x01;  // otra vez los bytes de verdad
        update::Ed25519Seed other{};
        update::ed25519RandomSeed(other);
        writeAll(sig_file, update::signatureText(update::ed25519Sign(other, zip_bytes.data(), zip_bytes.size()), "x"));
        check(!update::verifyPackage(r, zip, signed_check, &error), "firma de una clave que no es del motor: se rechaza");
        writeAll(sig_file, "esto no es una firma\n");
        check(!update::verifyPackage(r, zip, signed_check, &error), ".sig roto: se rechaza");
        // La firma tambien puede ir en el JSON del feed.
        r.sig_url.clear();
        r.signature = update::toHex(good);
        check(update::verifyPackage(r, zip, signed_check, &error) && signed_check.signature, "firma en el feed (\"signature\")");
        // require_signature: sin firma no se instala.
        r.signature.clear();
        {
            update::Settings s = update::loadSettings();
            s.require_signature = true;
            update::saveSettings(s);
            check(update::loadSettings().require_signature, "update.RequireSignature se guarda en update.json");
            check(!update::verifyPackage(r, zip, signed_check, &error) && error.find("require_signature") != std::string::npos,
                  "con require_signature, una release sin firma no se instala");
            s.require_signature = false;
            update::saveSettings(s);
            check(update::verifyPackage(r, zip, signed_check, &error) && signed_check.unsigned_release,
                  "require_signature apagado (por defecto): se instala con aviso");
        }
        // Sin claves de confianza (un build sin clave): una release firmada no se acepta a ciegas.
        update::setReleasePublicKeysForTesting({update::Ed25519PublicKey{}});
        r.signature = update::toHex(good);
        check(!update::verifyPackage(r, zip, signed_check, &error) && error.find("clave") != std::string::npos,
              "sin clave publica en el actualizador: la firma no se puede dar por buena");
        update::setReleasePublicKeysForTesting({});
        check(!update::releasePublicKeys().empty(), "las claves del motor vuelven tras la prueba");
        update::wipe(seed.data(), seed.size());
        {
            // La clave publica del motor es la de la privada de las releases:
            // este mensaje lo firmo esa clave (fuera del repositorio).
            const std::string message = "Cramion: prueba de la clave de las releases";
            update::Ed25519Signature release_sig{};
            check(update::parseSignatureText("be30594922e73e797a58d4645873be04f08003be1774c39d6e5d6981e479274638d178ca"
                                             "d8d7873c277fb3b990274237941b7fe87f9d309d09cac6db0abded0e",
                                             release_sig),
                  "firma de prueba de la clave de releases");
            bool any = false;
            for (const update::Ed25519PublicKey& key : update::releasePublicKeys())
                any = any || update::ed25519Verify(release_sig, key, message.data(), message.size());
            check(any, "la clave publica del motor verifica una firma de la clave de releases");
            check(update::toHex(update::releasePublicKeys()[0]) ==
                      "8c8adaf312b020e21ade46cb73e596c66ea22ba1020a2db5fbbaa6d98ce9484b",
                  "la primera clave del motor es cramion-release-ed25519");
        }

        std::cout << "Solo HTTPS\n";
        check(update::secureUrl("https://github.com/x.zip") && update::secureUrl(fileUrl(zip)) &&
                  update::secureUrl(update::narrow(zip.wstring())),
              "https://, file:/// y rutas locales se aceptan");
        const bool http_rejected = !update::secureUrl("http://github.com/x.zip", &error) && error.find("HTTPS") != std::string::npos;
        check(http_rejected, "http:// se rechaza (" + error + ")");
        check(!update::secureUrl("ftp://x/y.zip"), "ftp:// se rechaza");
#if defined(_WIN32)
        // Una ruta de red no es un archivo de este PC: iria por SMB, sin HTTPS
        // (secureUrl solo mira el texto: no se toca la red).
        check(!update::secureUrl("\\\\servidor\\carpeta\\Cramion-win64.zip", &error) && error.find("red") != std::string::npos &&
                  !update::secureUrl("//servidor/carpeta/Cramion-win64.zip") &&
                  !update::secureUrl("file:///%5C%5Cservidor%5Ccarpeta%5CCramion-win64.zip") &&
                  !update::secureUrl("\\\\?\\UNC\\servidor\\carpeta\\Cramion-win64.zip"),
              "una ruta de red (\\\\servidor\\carpeta) se rechaza");
        check(update::secureUrl("\\\\?\\C:\\Descargas\\Cramion-win64.zip"), "una ruta local con prefijo \\\\?\\ se acepta");
        check(!update::secureUrl("\\\\?\\GLOBALROOT\\Device\\Mup\\servidor\\carpeta\\Cramion-win64.zip") &&
                  !update::secureUrl("\\\\.\\UNC\\servidor\\carpeta\\Cramion-win64.zip") &&
                  update::secureUrl("\\\\.\\D:\\Descargas\\Cramion-win64.zip"),
              "con prefijo solo vale una unidad (\\\\?\\GLOBALROOT\\Device\\Mup\\... es de red)");
#endif
        update::Release insecure = release;
        insecure.zip_url = "http://127.0.0.1:9/Cramion-win64.zip";
        check(!update::downloadPackage(insecure, root / "downloads" / "http.zip", {}, &error) &&
                  error.find("HTTPS") != std::string::npos && !fs::exists(root / "downloads" / "http.zip"),
              "el zip por http:// no se descarga");
        update::Release from_http;
        check(!update::fetchLatest("http://127.0.0.1:9/latest.json", from_http, &error) && error.find("HTTPS") != std::string::npos,
              "un feed por http:// no se consulta");
        insecure = release;
        insecure.sha256.clear();
        insecure.sha256_url = "http://127.0.0.1:9/Cramion-win64.zip.sha256";
        check(!update::verifyPackage(insecure, zip, &verified, &error) && error.find("HTTPS") != std::string::npos,
              "el .sha256 por http:// no se descarga");
        setEnv("CRAMION_UPDATE_DEV", &one);
        check(update::secureUrl("http://127.0.0.1:9/x.zip"), "modo de desarrollo: http:// se admite");
#if defined(_WIN32)
        check(update::secureUrl("\\\\servidor\\carpeta\\Cramion-win64.zip"), "modo de desarrollo: una ruta de red se admite");
#endif
        setEnv("CRAMION_UPDATE_DEV", nullptr);
    }
    check(!update::downloadFile(release.zip_url, root / "downloads" / "cancelada.zip",
                                [](std::uint64_t, std::uint64_t) { return false; }, &error) &&
              !fs::exists(root / "downloads" / "cancelada.zip") && !fs::exists(root / "downloads" / "cancelada.zip.part"),
          "cancelar no deja archivos");

    const fs::path staged = root / "staged";
    check(update::extractZip(zip, staged, {}, &error), "descomprime (deflate de cmake): " + error);
    check(readAll(staged / "CramionEditor.exe") == "editor nuevo", "quita la carpeta Cramion-9.9.9-win64/");
    check(readAll(staged / "README.md") == readAll(fixture / "pkg" / "Cramion-9.9.9-win64" / "README.md"), "archivo comprimido intacto");
    check(readAll(staged / "docs" / "manual" / "index.html") == "<html>manual nuevo</html>", "subcarpetas");
    check(update::looksLikeEnginePackage(staged), "parece un paquete del motor");

    writeStoredZip(root / "evil.zip", {{"ok.txt", "bien"}, {"../fuera.txt", "mal"}});
    check(!update::extractZip(root / "evil.zip", root / "evil", {}, &error) && !fs::exists(root / "fuera.txt"),
          "rechaza ../ (" + error + ")");
    writeStoredZip(root / "crc.zip", {{"a/x.txt", "hola"}}, true);
    check(!update::extractZip(root / "crc.zip", root / "crc", {}, &error) && error.find("CRC") != std::string::npos,
          "detecta CRC malo");
    writeStoredZip(root / "flat.zip", {{"x.txt", "hola"}, {"sub/y.txt", "adios"}});
    check(update::extractZip(root / "flat.zip", root / "flat", {}, &error) && readAll(root / "flat" / "sub" / "y.txt") == "adios",
          "zip sin carpeta comun se deja igual");

#if defined(_WIN32)
    std::cout << "Authenticode\n";
    {
        int signed_count = -1;
        const update::AuthenticodeResult plain = update::checkAuthenticode(staged / "CramionEditor.exe");
        check(plain.status == update::AuthenticodeStatus::NotSigned,
              std::string("un .exe sin firma: ") + update::authenticodeStatusName(plain.status) + " " + plain.detail);
        check(update::checkPackageAuthenticode(staged, &error, &signed_count) && signed_count == 0,
              "paquete sin firmar: se acepta (hoy el motor sale sin firmar)");
        // El cmake.exe oficial viene firmado por Kitware: una firma buena y,
        // con un byte cambiado, una rota. Se salta con un cmake sin firma.
        const fs::path sample = fs::path(update::widen(CRAMION_SIGNED_SAMPLE));
        const update::AuthenticodeResult good = update::checkAuthenticode(sample);
        if (good.status != update::AuthenticodeStatus::Valid && good.status != update::AuthenticodeStatus::Untrusted) {
            std::cout << "  (se salta: " << update::narrow(sample.wstring()) << " no viene firmado: "
                      << update::authenticodeStatusName(good.status) << " " << good.detail << ")\n";
        } else {
            // Untrusted: firmado, pero este PC no tiene la raiz sin red (se acepta con aviso).
            check(!good.publisher.empty(), std::string(update::authenticodeStatusName(good.status)) + " de " + good.publisher);
            const fs::path signed_dir = root / "authenticode";
            fs::create_directories(signed_dir);
            fs::copy_file(sample, signed_dir / "firmado.exe", fs::copy_options::overwrite_existing, ec);
            std::string warning;
            check(update::checkPackageAuthenticode(signed_dir, &error, &signed_count, &warning) &&
                      signed_count == (good.status == update::AuthenticodeStatus::Valid ? 1 : 0) &&
                      warning.empty() == (good.status == update::AuthenticodeStatus::Valid),
                  "paquete con un .exe firmado: se acepta y se cuenta");
            std::string bytes = readAll(signed_dir / "firmado.exe");
            bytes[bytes.size() / 2] ^= 0x5a;  // en el codigo, lejos de la firma
            writeAll(signed_dir / "firmado.exe", bytes);
            const update::AuthenticodeResult broken = update::checkAuthenticode(signed_dir / "firmado.exe");
            check(broken.status == update::AuthenticodeStatus::Invalid,
                  std::string("un .exe firmado y cambiado despues: ") + update::authenticodeStatusName(broken.status) + " (" +
                      broken.detail + ")");
            check(!update::checkPackageAuthenticode(signed_dir, &error) && error.find("firmado.exe") != std::string::npos,
                  "paquete con una firma rota: no se instala");
        }
        // Que decide cada codigo de WinVerifyTrust: solo bloquea lo que demuestra
        // un archivo cambiado o un firmante desautorizado; lo que no se puede
        // validar en este PC (sin red) se acepta con aviso.
        using update::AuthenticodeStatus;
        const auto status_of = [](HRESULT status, DWORD last) {
            return update::classifyAuthenticode(static_cast<long>(status), static_cast<unsigned long>(last)).status;
        };
        check(status_of(ERROR_SUCCESS, 0) == AuthenticodeStatus::Valid, "codigo: correcto");
        check(status_of(TRUST_E_NOSIGNATURE, static_cast<DWORD>(TRUST_E_NOSIGNATURE)) == AuthenticodeStatus::NotSigned &&
                  status_of(TRUST_E_NOSIGNATURE, ERROR_SUCCESS) == AuthenticodeStatus::NotSigned &&
                  status_of(TRUST_E_SUBJECT_FORM_UNKNOWN, 0) == AuthenticodeStatus::NotSigned,
              "codigo: sin firma");
        check(status_of(TRUST_E_BAD_DIGEST, 0) == AuthenticodeStatus::Invalid &&
                  status_of(TRUST_E_EXPLICIT_DISTRUST, 0) == AuthenticodeStatus::Invalid &&
                  status_of(TRUST_E_CERT_SIGNATURE, 0) == AuthenticodeStatus::Invalid &&
                  status_of(CERT_E_REVOKED, 0) == AuthenticodeStatus::Invalid,
              "codigo: cambiado despues de firmar, desautorizado o revocado: no se instala");
        check(status_of(CERT_E_UNTRUSTEDROOT, 0) == AuthenticodeStatus::Untrusted &&
                  status_of(CERT_E_CHAINING, 0) == AuthenticodeStatus::Untrusted &&
                  status_of(CERT_E_EXPIRED, 0) == AuthenticodeStatus::Untrusted &&
                  status_of(CRYPT_E_SECURITY_SETTINGS, 0) == AuthenticodeStatus::Untrusted,
              "codigo: certificado que no se puede validar sin red: aviso");
        const update::AuthenticodeResult time_stamp = update::classifyAuthenticode(static_cast<long>(TRUST_E_TIME_STAMP), 0);
        check(time_stamp.status == AuthenticodeStatus::Untrusted && time_stamp.detail.find("0x80096005") != std::string::npos,
              "codigo: otro (sello de tiempo) da aviso con el codigo, no bloquea: " + time_stamp.detail);
        check(status_of(TRUST_E_NOSIGNATURE, ERROR_SHARING_VIOLATION) == AuthenticodeStatus::Untrusted,
              "codigo: una firma que no se pudo leer (archivo cogido por otro programa): aviso");
    }
#endif

    std::cout << "Instalacion\n";
    const fs::path install = root / "install";
    writeAll(install / "CramionEditor.exe", "editor viejo");
    writeAll(install / "shaders" / "mesh.vert.spv", "shader viejo");
    writeAll(install / "assets" / "mio.txt", "no tocar");
    {
        // Un archivo bloqueado del todo: falla y todo vuelve a como estaba.
#if defined(_WIN32)
        HANDLE lock = CreateFileW((install / "shaders" / "mesh.vert.spv").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        check(lock != INVALID_HANDLE_VALUE, "bloqueo de prueba");
        const bool ok = update::installFiles(staged, install, {}, &error);
        CloseHandle(lock);
#else
        // Linux no bloquea archivos abiertos: una carpeta sin permiso de
        // escritura impide renombrar (como root no vale la prueba).
        const std::string shaders = (install / "shaders").string();
        check(chmod(shaders.c_str(), 0555) == 0 && geteuid() != 0, "bloqueo de prueba (carpeta de solo lectura)");
        const bool ok = update::installFiles(staged, install, {}, &error);
        chmod(shaders.c_str(), 0755);
#endif
        check(!ok, "falla con un archivo bloqueado (" + error + ")");
        check(readAll(install / "CramionEditor.exe") == "editor viejo", "vuelta atras: el editor viejo sigue");
        check(!fs::exists(install / "CramionUpdater.exe"), "vuelta atras: no quedan archivos nuevos");
        bool leftovers = false;
        for (const auto& e : fs::recursive_directory_iterator(install)) {
            if (e.path().wstring().find(update::kOldSuffix) != std::wstring::npos) leftovers = true;
        }
        check(!leftovers, "vuelta atras: sin .cramion-old");
    }
    std::uint64_t installed = 0;
    check(update::installFiles(staged, install,
                               [&](std::uint64_t done, std::uint64_t) {
                                   installed = done;
                                   return true;
                               },
                               &error),
          "instala: " + error);
    check(readAll(install / "CramionEditor.exe") == "editor nuevo" && readAll(install / "shaders" / "mesh.vert.spv") == "shader nuevo",
          "archivos reemplazados");
    check(readAll(install / "assets" / "mio.txt") == "no tocar", "lo que no viene en el paquete no se toca");
    check(installed > 0, "progreso de la instalacion");
    check(!fs::exists(install / L"CramionEditor.exe.cramion-old"), "los viejos libres se borran al momento");
    check(update::cleanupOldFiles() == 0, "limpieza sin pendientes");
    {
        // Un viejo en uso (como el propio actualizador): queda apuntado y se
        // borra al liberarse.
        writeAll(install / "CramionUpdater.exe", "actualizador en uso");
#if defined(_WIN32)
        HANDLE in_use = CreateFileW((install / "CramionUpdater.exe").c_str(), GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
        auto in_use = std::make_unique<std::ifstream>(install / "CramionUpdater.exe", std::ios::binary);
#endif
        check(update::installFiles(staged, install, {}, &error), "instala con un archivo abierto (renombrable): " + error);
        check(readAll(install / "CramionUpdater.exe") == "actualizador nuevo", "el abierto se reemplaza igual");
#if defined(_WIN32)
        CloseHandle(in_use);
#else
        in_use.reset();
#endif
        check(update::cleanupOldFiles() == 0 && !fs::exists(install / L"CramionUpdater.exe.cramion-old"),
              "al volver a abrir se borra el viejo");
    }

    std::cout << "Ajustes, reopen.json y procesos\n";
    {
        update::Settings s = update::loadSettings();
        check(s.check_on_startup && s.skipped_version.empty(), "ajustes por defecto");
        s.check_on_startup = false;
        s.skipped_version = "9.9.9";
        update::saveSettings(s);
        const update::Settings t = update::loadSettings();
        check(!t.check_on_startup && t.skipped_version == "9.9.9", "ajustes guardados");
        check(update::feedUrl() == update::kDefaultFeed && !update::betaChannel(), "feed por defecto: GitHub, canal estable");
        s.channel = "beta";
        update::saveSettings(s);
        check(update::betaChannel() && update::feedUrl() == update::kBetaFeed, "canal beta: la lista de releases");
        s.channel = "estable";
        update::saveSettings(s);
        const fs::path feed_env = "file:///C:/feed.json";
        setEnv("CRAMION_UPDATE_FEED", &feed_env);
        check(update::feedUrl() == "file:///C:/feed.json", "CRAMION_UPDATE_FEED manda");
        setEnv("CRAMION_UPDATE_FEED", nullptr);

        update::addReopenProject(L"C:/Proyectos/Mi juego/Mi juego.crproj");
        update::addReopenProject(L"C:/Proyectos/Mi juego/Mi juego.crproj");
        update::addReopenProject(L"C:/Proyectos/Otro/Otro.crproj");
        update::markReopenHub();
        const update::ReopenList list = update::takeReopenList();
        check(list.projects.size() == 2 && list.hub, "reopen: 2 proyectos sin repetir y el Hub");
        check(update::takeReopenList().projects.empty(), "reopen se vacia al leerlo");
        check(update::runningEngineApps(install, currentPid()).empty(), "ningun editor abierto en la carpeta de prueba");
        check(update::quoteArgument(L"C:\\a b\\c.crproj") == L"\"C:\\a b\\c.crproj\"", "argumento con espacios");
        check(update::quoteArgument(L"C:\\a b\\") == L"\"C:\\a b\\\\\"", "barra final antes de la comilla");
    }

    if (online) {
        std::cout << "GitHub (en linea)\n";
        update::Release r;
        const bool ok = update::fetchLatest(update::kDefaultFeed, r, &error);
        check(ok, "consulta a GitHub: " + (ok ? r.tag + " " + (r.zip_url.empty() ? "(sin paquete)" : update::formatBytes(r.zip_size)) : error));
    }

    fs::remove_all(root, ec);
    if (g_failures == 0) {
        std::cout << "TODO OK\n";
        return 0;
    }
    std::cout << g_failures << " fallo(s)\n";
    return 1;
}
