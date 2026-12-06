// crfirma: claves, firma y comprobacion Ed25519 de las releases de Cramion
// (ver CramionUpdater/Signature.h).
//
//   crfirma claves <clave.key>                   par nuevo (no pisa uno que exista)
//   crfirma publica <clave.key>                  la clave publica de una privada
//   crfirma firmar <clave.key> <archivo> [<archivo.sig>]
//   crfirma verificar <archivo> [<archivo.sig>] [--clave <hex|archivo.pub>]
//                                                sin --clave: las claves del motor
//   crfirma authenticode <archivo.exe>           la firma Authenticode (Windows)
//
// La clave privada se queda FUERA del repositorio y del zip (por ejemplo
// D:/Trabajo/NewProyects/claves/cramion-release-ed25519.key). Al crearla, en
// Windows su permiso queda solo para el propietario, SYSTEM y Administradores.
// cmake/PackageRelease.cmake llama a "crfirma firmar" con CRAMION_SIGN_KEY.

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
#include <aclapi.h>
#include <sddl.h>
#else
#include <sys/stat.h>
#endif

#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace cramion;

namespace {

fs::path pathArg(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string readAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Solo el propietario (y SYSTEM y Administradores) pueden leer la clave.
bool restrictToOwner(const fs::path& file) {
#if defined(_WIN32)
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;OW)(A;;FA;;;SY)(A;;FA;;;BA)", SDDL_REVISION_1,
                                                              &sd, nullptr)) {
        return false;
    }
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    bool ok = GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present;
    if (ok) {
        std::wstring path = file.wstring();
        ok = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                   nullptr, nullptr, dacl, nullptr) == ERROR_SUCCESS;
    }
    LocalFree(sd);
    return ok;
#else
    return chmod(file.c_str(), 0600) == 0;
#endif
}

int usage() {
    std::cerr << "crfirma: firma Ed25519 (RFC 8032) de las releases de Cramion\n\n"
                 "  crfirma claves <clave.key>                       crea el par de claves (no pisa uno que exista)\n"
                 "  crfirma publica <clave.key>                      muestra la clave publica\n"
                 "  crfirma firmar <clave.key> <archivo> [<firma>]   escribe <archivo>.sig\n"
                 "  crfirma verificar <archivo> [<firma>] [--clave <hex|archivo.pub>]\n"
                 "                                                   sin --clave: las claves de este motor\n"
                 "  crfirma authenticode <archivo.exe>               comprueba la firma Authenticode\n\n"
                 "La clave privada NUNCA va en el repositorio ni en el zip.\n";
    return 2;
}

void printPublicKey(const update::Ed25519PublicKey& key) {
    std::cout << "Clave publica: " << update::toHex(key) << "\n";
    std::cout << "Para el codigo (CramionUpdater/src/Signature.cpp, kReleaseKeys):\n    Ed25519PublicKey{";
    for (std::size_t i = 0; i < key.size(); ++i) {
        if (i % 8 == 0) std::cout << "\n        ";
        char byte[8];
        std::snprintf(byte, sizeof(byte), "0x%02x,", key[i]);
        std::cout << byte << (i % 8 == 7 ? "" : " ");
    }
    std::cout << "\n    },\n";
}

int run(const std::vector<std::string>& args) {
    if (args.empty()) return usage();
    const std::string& cmd = args[0];
    std::string error;

    if ((cmd == "claves" || cmd == "keygen") && args.size() == 2) {
        const fs::path file = pathArg(args[1]);
        update::Ed25519Seed seed{};
        if (!update::ed25519RandomSeed(seed)) {
            std::cerr << "crfirma: no se pudo obtener una semilla aleatoria del sistema\n";
            return 1;
        }
        const bool ok = update::writeSeedFile(file, seed, &error);
        const update::Ed25519PublicKey key = update::ed25519PublicKey(seed);
        update::wipe(seed.data(), seed.size());
        if (!ok) {
            std::cerr << "crfirma: " << error << "\n";
            return 1;
        }
        if (!restrictToOwner(file)) std::cerr << "crfirma: aviso: no se pudo limitar el permiso de " << args[1] << "\n";
        std::cout << "Clave privada: " << args[1] << " (guardala fuera del repositorio y con copia de seguridad)\n";
        printPublicKey(key);
        return 0;
    }
    if ((cmd == "publica" || cmd == "pubkey") && args.size() == 2) {
        update::Ed25519Seed seed{};
        if (!update::readSeedFile(pathArg(args[1]), seed, &error)) {
            std::cerr << "crfirma: " << error << "\n";
            return 1;
        }
        printPublicKey(update::ed25519PublicKey(seed));
        update::wipe(seed.data(), seed.size());
        return 0;
    }
    if ((cmd == "firmar" || cmd == "sign") && (args.size() == 3 || args.size() == 4)) {
        update::Ed25519Seed seed{};
        if (!update::readSeedFile(pathArg(args[1]), seed, &error)) {
            std::cerr << "crfirma: " << error << "\n";
            return 1;
        }
        const fs::path file = pathArg(args[2]);
        fs::path sig = args.size() == 4 ? pathArg(args[3]) : fs::path(file.wstring() + L".sig");
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            update::wipe(seed.data(), seed.size());
            std::cerr << "crfirma: no se puede leer " << args[2] << "\n";
            return 1;
        }
        // Ed25519 firma el mensaje entero (dos pasadas internas): el zip va a memoria.
        const std::vector<char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const update::Ed25519Signature signature = update::ed25519Sign(seed, data.data(), data.size());
        const update::Ed25519PublicKey key = update::ed25519PublicKey(seed);
        update::wipe(seed.data(), seed.size());
        // Comprobada antes de escribirla (con la publica de esta clave).
        if (!update::ed25519Verify(signature, key, data.data(), data.size())) {
            std::cerr << "crfirma: la firma recien hecha no se comprueba (no deberia pasar)\n";
            return 1;
        }
        std::ofstream out(sig, std::ios::binary | std::ios::trunc);
        out << update::signatureText(signature, update::narrow(file.filename().wstring()));
        out.close();
        if (!out) {
            std::cerr << "crfirma: no se pudo escribir " << update::narrow(sig.wstring()) << "\n";
            return 1;
        }
        std::cout << "Firmado: " << update::narrow(sig.wstring()) << " (clave publica " << update::toHex(key).substr(0, 16)
                  << "...)\n";
        return 0;
    }
    if (cmd == "verificar" || cmd == "verify") {
        std::vector<std::string> positional;
        std::string key_arg;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--clave" || args[i] == "--key") {
                if (i + 1 >= args.size()) return usage();
                key_arg = args[++i];
            } else {
                positional.push_back(args[i]);
            }
        }
        if (positional.empty() || positional.size() > 2) return usage();
        const fs::path file = pathArg(positional[0]);
        const fs::path sig = positional.size() == 2 ? pathArg(positional[1]) : fs::path(file.wstring() + L".sig");
        update::Ed25519Signature signature{};
        if (!update::parseSignatureText(readAll(sig), signature)) {
            std::cerr << "crfirma: " << update::narrow(sig.wstring()) << " no tiene una firma (128 cifras hexadecimales)\n";
            return 1;
        }
        std::vector<update::Ed25519PublicKey> keys;
        if (!key_arg.empty()) {
            update::Ed25519PublicKey key{};
            if (!update::parsePublicKeyText(key_arg, key) && !update::parsePublicKeyText(readAll(pathArg(key_arg)), key)) {
                std::cerr << "crfirma: --clave no es una clave publica (64 cifras) ni un archivo con ella\n";
                return 1;
            }
            keys.push_back(key);
        }
        int which = -1;
        if (!update::verifyReleaseSignatureFile(signature, file, &error, keys, &which)) {
            std::cerr << "crfirma: NO VALE: " << error << "\n";
            return 1;
        }
        std::cout << "Firma valida (" << (key_arg.empty() ? "clave " + std::to_string(which + 1) + " del motor" : "clave dada")
                  << ")\n";
        return 0;
    }
    if (cmd == "authenticode" && args.size() == 2) {
        const update::AuthenticodeResult r = update::checkAuthenticode(pathArg(args[1]));
        std::cout << args[1] << ": " << update::authenticodeStatusName(r.status)
                  << (r.publisher.empty() ? std::string() : " (" + r.publisher + ")")
                  << (r.detail.empty() ? std::string() : ": " + r.detail) << "\n";
        return r.status == update::AuthenticodeStatus::Invalid ? 1 : 0;
    }
    return usage();
}

}  // namespace

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(update::narrow(argv[i]));
#else
int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
#endif
    try {
        return run(args);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "crfirma: %s\n", e.what());
        return 1;
    }
}
