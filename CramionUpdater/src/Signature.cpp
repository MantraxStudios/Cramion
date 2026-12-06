// Firma Ed25519 de las releases y Authenticode (ver Signature.h).

#include <CramionUpdater/Signature.h>
#include <CramionUpdater/Update.h>

#include <monocypher-ed25519.h>
#include <monocypher.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>
#else
#include <cerrno>
#include <sys/random.h>
#endif

#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace cramion::update {

namespace {

void setError(std::string* error, const std::string& text) {
    if (error != nullptr) *error = text;
}

// Claves publicas de las releases oficiales. La privada de la primera esta
// fuera del repositorio (D:/Trabajo/NewProyects/claves/cramion-release-ed25519.key;
// otra se crea con "crfirma claves"). Para cambiar de clave: anadir la nueva
// DESPUES, publicar una version con las dos y solo entonces firmar con la nueva.
constexpr Ed25519PublicKey kReleaseKeys[] = {
    // cramion-release-ed25519 (04/12/2026)
    // 8c8adaf312b020e21ade46cb73e596c66ea22ba1020a2db5fbbaa6d98ce9484b
    Ed25519PublicKey{0x8c, 0x8a, 0xda, 0xf3, 0x12, 0xb0, 0x20, 0xe2,
                     0x1a, 0xde, 0x46, 0xcb, 0x73, 0xe5, 0x96, 0xc6,
                     0x6e, 0xa2, 0x2b, 0xa1, 0x02, 0x0a, 0x2d, 0xb5,
                     0xfb, 0xba, 0xa6, 0xd9, 0x8c, 0xe9, 0x48, 0x4b},
};

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// El primer token de 2*size cifras hexadecimales (separado por espacios o
// saltos de linea). Las lineas que empiezan por # se saltan.
bool firstHexToken(const std::string& text, std::uint8_t* out, std::size_t size) {
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        std::size_t i = 0;
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i < line.size() && line[i] == '#') continue;
        while (i < line.size()) {
            while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
            std::size_t end = i;
            while (end < line.size() && !std::isspace(static_cast<unsigned char>(line[end]))) ++end;
            if (end - i == size * 2 && fromHex(std::string_view(line).substr(i, end - i), out, size)) return true;
            i = end;
        }
    }
    return false;
}

bool allZero(const Ed25519PublicKey& key) {
    for (const std::uint8_t b : key) {
        if (b != 0) return false;
    }
    return true;
}

}  // namespace

// --- Ed25519 -------------------------------------------------------------------------

void wipe(void* data, std::size_t size) { crypto_wipe(data, size); }

Ed25519PublicKey ed25519PublicKey(const Ed25519Seed& seed) {
    Ed25519Seed copy = seed;  // crypto_ed25519_key_pair borra la semilla que recibe
    std::uint8_t secret[64];
    Ed25519PublicKey key{};
    crypto_ed25519_key_pair(secret, key.data(), copy.data());
    crypto_wipe(secret, sizeof(secret));
    return key;
}

Ed25519Signature ed25519Sign(const Ed25519Seed& seed, const void* message, std::size_t size) {
    Ed25519Seed copy = seed;
    std::uint8_t secret[64];
    Ed25519PublicKey key{};
    crypto_ed25519_key_pair(secret, key.data(), copy.data());
    Ed25519Signature signature{};
    crypto_ed25519_sign(signature.data(), secret, static_cast<const std::uint8_t*>(message), size);
    crypto_wipe(secret, sizeof(secret));
    return signature;
}

bool ed25519Verify(const Ed25519Signature& signature, const Ed25519PublicKey& key, const void* message,
                   std::size_t size) {
    return crypto_ed25519_check(signature.data(), key.data(), static_cast<const std::uint8_t*>(message), size) == 0;
}

struct Ed25519Verifier::State {
    Ed25519Signature signature{};
    Ed25519PublicKey key{};
    crypto_sha512_ctx sha{};
    bool finished = false;
};

Ed25519Verifier::Ed25519Verifier(const Ed25519Signature& signature, const Ed25519PublicKey& key)
    : state_(std::make_unique<State>()) {
    state_->signature = signature;
    state_->key = key;
    // h = SHA-512(R || A || M) mod L, con R la primera mitad de la firma.
    crypto_sha512_init(&state_->sha);
    crypto_sha512_update(&state_->sha, signature.data(), 32);
    crypto_sha512_update(&state_->sha, key.data(), key.size());
}

Ed25519Verifier::~Ed25519Verifier() = default;

void Ed25519Verifier::update(const void* data, std::size_t size) {
    if (state_->finished || size == 0) return;
    crypto_sha512_update(&state_->sha, static_cast<const std::uint8_t*>(data), size);
}

bool Ed25519Verifier::finish() {
    if (state_->finished) return false;
    state_->finished = true;
    std::uint8_t hash[64];
    crypto_sha512_final(&state_->sha, hash);
    std::uint8_t h_ram[32];
    crypto_eddsa_reduce(h_ram, hash);
    return crypto_eddsa_check_equation(state_->signature.data(), state_->key.data(), h_ram) == 0;
}

bool ed25519VerifyFile(const Ed25519Signature& signature, const Ed25519PublicKey& key, const fs::path& file,
                       std::string* error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        setError(error, "No se puede leer " + narrow(file.wstring()));
        return false;
    }
    Ed25519Verifier verifier(signature, key);
    std::vector<char> buffer(1 << 20);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) verifier.update(buffer.data(), static_cast<std::size_t>(got));
    }
    if (in.bad()) {
        setError(error, "No se pudo leer " + narrow(file.wstring()));
        return false;
    }
    if (!verifier.finish()) {
        setError(error, "La firma Ed25519 no corresponde a " + narrow(file.filename().wstring()));
        return false;
    }
    return true;
}

bool ed25519RandomSeed(Ed25519Seed& seed) {
#if defined(_WIN32)
    return BCryptGenRandom(nullptr, seed.data(), static_cast<ULONG>(seed.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    std::size_t done = 0;
    while (done < seed.size()) {
        const ssize_t n = getrandom(seed.data() + done, seed.size() - done, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
#endif
}

namespace {
std::vector<Ed25519PublicKey>& testingKeys() {
    static std::vector<Ed25519PublicKey> keys;
    return keys;
}
}  // namespace

std::span<const Ed25519PublicKey> releasePublicKeys() {
    if (!testingKeys().empty()) return std::span<const Ed25519PublicKey>(testingKeys());
    return std::span<const Ed25519PublicKey>(kReleaseKeys);
}

void setReleasePublicKeysForTesting(std::vector<Ed25519PublicKey> keys) { testingKeys() = std::move(keys); }

bool verifyReleaseSignatureFile(const Ed25519Signature& signature, const fs::path& file, std::string* error,
                                std::span<const Ed25519PublicKey> keys, int* which) {
    if (which != nullptr) *which = -1;
    if (keys.empty()) keys = releasePublicKeys();
    std::string last_error;
    bool any_key = false;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (allZero(keys[i])) continue;  // a ceros: hueco sin clave
        any_key = true;
        if (ed25519VerifyFile(signature, keys[i], file, &last_error)) {
            if (which != nullptr) *which = static_cast<int>(i);
            return true;
        }
        // Sin poder leer el archivo no tiene sentido probar mas claves.
        if (last_error.rfind("No se", 0) == 0) break;
    }
    setError(error, any_key ? last_error : std::string("Este actualizador no tiene ninguna clave publica para comprobar la firma"));
    return false;
}

// --- Texto -----------------------------------------------------------------------------

std::string toHex(const std::uint8_t* data, std::size_t size) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        out += kHex[data[i] >> 4];
        out += kHex[data[i] & 15];
    }
    return out;
}

bool fromHex(std::string_view text, std::uint8_t* out, std::size_t size) {
    if (text.size() != size * 2) return false;
    for (std::size_t i = 0; i < size; ++i) {
        const int hi = hexValue(text[2 * i]);
        const int lo = hexValue(text[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool parseSignatureText(const std::string& text, Ed25519Signature& out) {
    return firstHexToken(text, out.data(), out.size());
}

std::string signatureText(const Ed25519Signature& signature, const std::string& file_name) {
    return toHex(signature) + (file_name.empty() ? std::string() : "  " + file_name) + "\n";
}

bool parsePublicKeyText(const std::string& text, Ed25519PublicKey& out) { return firstHexToken(text, out.data(), out.size()); }

bool readSeedFile(const fs::path& file, Ed25519Seed& seed, std::string* error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        setError(error, "No se puede leer la clave privada " + narrow(file.wstring()));
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    const bool ok = firstHexToken(text, seed.data(), seed.size());
    crypto_wipe(text.data(), text.size());
    if (!ok) {
        setError(error, narrow(file.wstring()) + " no tiene una clave privada Ed25519 (64 cifras hexadecimales)");
        return false;
    }
    return true;
}

bool writeSeedFile(const fs::path& file, const Ed25519Seed& seed, std::string* error) {
    std::error_code ec;
    if (fs::exists(file, ec)) {
        setError(error, narrow(file.wstring()) + " ya existe: no se pisa una clave privada");
        return false;
    }
    if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        setError(error, "No se puede escribir " + narrow(file.wstring()));
        return false;
    }
    std::string text =
        "# Clave PRIVADA Ed25519 de las releases de Cramion (semilla de 32 bytes en hexadecimal).\n"
        "# NO la subas a git ni la metas en el zip: quien la tenga puede firmar actualizaciones.\n"
        "# Su clave publica: " +
        toHex(ed25519PublicKey(seed)) + "\n" + toHex(seed) + "\n";
    out << text;
    crypto_wipe(text.data(), text.size());
    out.close();
    if (!out) {
        setError(error, "No se pudo escribir " + narrow(file.wstring()));
        return false;
    }
    return true;
}

// --- Authenticode ------------------------------------------------------------------------

const char* authenticodeStatusName(AuthenticodeStatus status) {
    switch (status) {
        case AuthenticodeStatus::NotSigned: return "sin firma";
        case AuthenticodeStatus::Valid: return "firma valida";
        case AuthenticodeStatus::Invalid: return "firma NO valida";
        case AuthenticodeStatus::Unsupported: return "no comprobada";
        case AuthenticodeStatus::Untrusted: return "firma sin validar en este PC";
    }
    return "?";
}

#if defined(_WIN32)
AuthenticodeResult classifyAuthenticode(long status, unsigned long last_error) {
    AuthenticodeResult result;
    const DWORD last = static_cast<DWORD>(last_error);
    char code[16];
    std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(status));
    // Solo impide instalar lo que demuestra que un archivo firmado se cambio
    // despues de firmarlo (o que su firmante esta desautorizado). Lo demas (un
    // certificado o un sello de tiempo que no se pueden validar sin red, otra
    // directiva, un error al leer el archivo...) se acepta con aviso: el zip
    // ya se comprobo entero (SHA-256 y, si la trae, la firma Ed25519) y quitar
    // la firma daria lo mismo (sin firma se acepta). Asi una actualizacion no
    // se queda bloqueada por la cadena de un .dll de terceros que viene
    // firmado (NVIDIA, AMD, LunarG, el runtime de Microsoft) en un PC concreto.
    switch (status) {
        case ERROR_SUCCESS:
            result.status = AuthenticodeStatus::Valid;
            break;
        case TRUST_E_NOSIGNATURE:
        case TRUST_E_SUBJECT_FORM_UNKNOWN:
        case TRUST_E_PROVIDER_UNKNOWN:
            // Sin firma (o un archivo que no es un ejecutable). Como en el
            // ejemplo de Microsoft: TRUST_E_NOSIGNATURE con otro error de
            // fondo es una firma que esta pero no se pudo leer (estropeada, o
            // el archivo no se pudo abrir: un antivirus que lo tiene cogido).
            if (status == static_cast<LONG>(TRUST_E_NOSIGNATURE) && last != static_cast<DWORD>(TRUST_E_NOSIGNATURE) &&
                last != static_cast<DWORD>(TRUST_E_SUBJECT_FORM_UNKNOWN) &&
                last != static_cast<DWORD>(TRUST_E_PROVIDER_UNKNOWN) && last != ERROR_SUCCESS) {
                char last_code[16];
                std::snprintf(last_code, sizeof(last_code), "0x%08lX", static_cast<unsigned long>(last));
                result.status = AuthenticodeStatus::Untrusted;
                result.detail = std::string("la firma esta pero no se pudo leer (") + last_code + ")";
            } else {
                result.status = AuthenticodeStatus::NotSigned;
            }
            break;
        case TRUST_E_BAD_DIGEST:
            result.status = AuthenticodeStatus::Invalid;
            result.detail = "el archivo cambio despues de firmarse";
            break;
        case TRUST_E_EXPLICIT_DISTRUST:
            result.status = AuthenticodeStatus::Invalid;
            result.detail = "el certificado esta marcado como no fiable";
            break;
        case TRUST_E_CERT_SIGNATURE:
            result.status = AuthenticodeStatus::Invalid;
            result.detail = "la firma del certificado no es valida";
            break;
        case CERT_E_REVOKED:
            result.status = AuthenticodeStatus::Invalid;
            result.detail = "el certificado esta revocado";
            break;
        // La firma esta intacta pero su certificado no se puede validar aqui:
        // sin red (WTD_CACHE_ONLY_URL_RETRIEVAL) Windows no descarga la raiz ni
        // los intermedios que le falten. Quitar la firma daria lo mismo (sin
        // firma se acepta), asi que no impide instalar: se avisa.
        case CERT_E_UNTRUSTEDROOT:
        case CERT_E_CHAINING:
            result.status = AuthenticodeStatus::Untrusted;
            result.detail = "el certificado no llega a una entidad de confianza de este PC";
            break;
        case CERT_E_EXPIRED:
            result.status = AuthenticodeStatus::Untrusted;
            result.detail = "el certificado caduco (y la firma no tiene sello de tiempo)";
            break;
        case CRYPT_E_SECURITY_SETTINGS:
            result.status = AuthenticodeStatus::Untrusted;
            result.detail = "la directiva de seguridad de este PC no permite comprobarla";
            break;
        default:
            // Otro motivo (TRUST_E_TIME_STAMP, CERT_E_WRONG_USAGE...): no
            // demuestra que el archivo cambiara. Se acepta con aviso.
            result.status = AuthenticodeStatus::Untrusted;
            result.detail = std::string("no se pudo validar (WinVerifyTrust ") + code + ")";
            break;
    }
    return result;
}

AuthenticodeResult checkAuthenticode(const fs::path& file) {
    std::string publisher;
    WINTRUST_FILE_INFO info{};
    info.cbStruct = sizeof(info);
    const std::wstring path = file.wstring();
    info.pcwszFilePath = path.c_str();
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    // Sin red: ni revocacion ni descarga de certificados (solo la cache).
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
    const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    const DWORD last = GetLastError();
    // El firmante (aunque la firma no valga, sirve para el mensaje).
    if (data.hWVTStateData != nullptr) {
        if (CRYPT_PROVIDER_DATA* provider = WTHelperProvDataFromStateData(data.hWVTStateData); provider != nullptr) {
            CRYPT_PROVIDER_SGNR* signer = WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0);
            if (signer != nullptr && signer->csCertChain > 0 && signer->pasCertChain != nullptr &&
                signer->pasCertChain[0].pCert != nullptr) {
                wchar_t name[512] = {};
                if (CertGetNameStringW(signer->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 512) > 1) {
                    publisher = narrow(name);
                }
            }
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);

    AuthenticodeResult result = classifyAuthenticode(status, last);
    result.publisher = std::move(publisher);
    return result;
}
#else
AuthenticodeResult classifyAuthenticode(long, unsigned long) { return {}; }
AuthenticodeResult checkAuthenticode(const fs::path&) { return {}; }
#endif

}  // namespace cramion::update
