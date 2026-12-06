#ifndef CRAMION_UPDATER_SIGNATURE_H
#define CRAMION_UPDATER_SIGNATURE_H

// Autenticidad de las releases de Cramion (ROADMAP 3.5, "Actualizador:
// autenticidad (Ed25519) y firma Authenticode").
//
// Ed25519 (RFC 8032) con Monocypher 4.0.2 (crypto_ed25519_*, CC0 o
// BSD-2-Clause, ver THIRD_PARTY_NOTICES.md). La release publica junto a
// Cramion-win64.zip el archivo Cramion-win64.zip.sig: la firma de los bytes
// del zip (64 bytes en hexadecimal, como el .sha256). El actualizador trae las
// claves publicas (releasePublicKeys) y, si la release trae firma, exige que
// valga con una de ellas.
//
// La clave privada NUNCA va en el repositorio ni en el zip: la guarda quien
// publica (por ejemplo D:/Trabajo/NewProyects/claves/) y la usa crfirma al
// empaquetar (cmake/PackageRelease.cmake con CRAMION_SIGN_KEY).
//
// Authenticode: sin certificado de firma de codigo los .exe salen sin firmar;
// si un .exe del paquete viene firmado, la firma se comprueba (WinVerifyTrust,
// sin red) y una firma rota (el archivo cambio despues de firmarse) impide
// instalar. Lo que no se puede validar en ese PC se acepta con aviso.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cramion::update {

// --- Ed25519 ---------------------------------------------------------------------

using Ed25519Seed = std::array<std::uint8_t, 32>;  // la clave privada (semilla)
using Ed25519PublicKey = std::array<std::uint8_t, 32>;
using Ed25519Signature = std::array<std::uint8_t, 64>;

// Clave publica de una semilla.
Ed25519PublicKey ed25519PublicKey(const Ed25519Seed& seed);
// Firma de un mensaje entero en memoria.
Ed25519Signature ed25519Sign(const Ed25519Seed& seed, const void* message, std::size_t size);
bool ed25519Verify(const Ed25519Signature& signature, const Ed25519PublicKey& key, const void* message,
                   std::size_t size);

// La misma comprobacion por trozos (un zip de cientos de MB sin cargarlo
// entero): SHA-512(R || A || mensaje) a medida que llega y la ecuacion al
// final, como crypto_ed25519_check.
class Ed25519Verifier {
public:
    Ed25519Verifier(const Ed25519Signature& signature, const Ed25519PublicKey& key);
    ~Ed25519Verifier();
    Ed25519Verifier(const Ed25519Verifier&) = delete;
    Ed25519Verifier& operator=(const Ed25519Verifier&) = delete;
    void update(const void* data, std::size_t size);
    bool finish();  // true = la firma vale

private:
    struct State;
    std::unique_ptr<State> state_;
};

// Un archivo, leido por trozos. false si la firma no vale o no se pudo leer
// (`error` dice cual).
bool ed25519VerifyFile(const Ed25519Signature& signature, const Ed25519PublicKey& key,
                       const std::filesystem::path& file, std::string* error = nullptr);

// Semilla aleatoria del sistema (BCryptGenRandom, getrandom).
bool ed25519RandomSeed(Ed25519Seed& seed);

// Las claves publicas de las releases oficiales: la actual primero y, al
// cambiar de clave, la siguiente a continuacion (asi las versiones viejas
// siguen aceptando las releases firmadas con la nueva).
std::span<const Ed25519PublicKey> releasePublicKeys();
// Solo para las pruebas (CramionUpdateTests): otras claves en lugar de las
// del motor; vacio = volver a las del motor. El actualizador no lo llama.
void setReleasePublicKeysForTesting(std::vector<Ed25519PublicKey> keys);
// Vale con alguna de `keys` (vacio = releasePublicKeys()). `which` = la que valio.
bool verifyReleaseSignatureFile(const Ed25519Signature& signature, const std::filesystem::path& file,
                                std::string* error = nullptr, std::span<const Ed25519PublicKey> keys = {},
                                int* which = nullptr);

// --- Texto (hexadecimal) -----------------------------------------------------------

std::string toHex(const std::uint8_t* data, std::size_t size);
template <std::size_t N>
std::string toHex(const std::array<std::uint8_t, N>& bytes) {
    return toHex(bytes.data(), N);
}
// Exactamente size*2 cifras hexadecimales (mayusculas o minusculas).
bool fromHex(std::string_view text, std::uint8_t* out, std::size_t size);
// El primer token del texto con 128 cifras: "<firma>  Cramion-win64.zip".
bool parseSignatureText(const std::string& text, Ed25519Signature& out);
// "<firma>  <archivo>\n" (lo que se publica en el .sig).
std::string signatureText(const Ed25519Signature& signature, const std::string& file_name);
bool parsePublicKeyText(const std::string& text, Ed25519PublicKey& out);

// Archivo de la clave privada: lineas con # son comentarios; la semilla, 64
// cifras hexadecimales. writeSeedFile no pisa uno que ya exista.
bool readSeedFile(const std::filesystem::path& file, Ed25519Seed& seed, std::string* error = nullptr);
bool writeSeedFile(const std::filesystem::path& file, const Ed25519Seed& seed, std::string* error = nullptr);
// Borra la semilla de la memoria (crypto_wipe).
void wipe(void* data, std::size_t size);

// --- Authenticode (Windows) ----------------------------------------------------------

enum class AuthenticodeStatus {
    NotSigned,    // sin firma: se acepta (hoy los .exe salen sin firmar)
    Valid,        // firma correcta y certificado de confianza
    Invalid,      // firma rota (archivo cambiado despues de firmar, certificado
                  // desautorizado o revocado, firma del certificado falsa): no se instala
    Unsupported,  // fuera de Windows
    Untrusted,    // firmado, pero no se pudo validar en este PC sin red (raiz
                  // desconocida, cadena incompleta, caducado, sello de tiempo, una
                  // firma que no se pudo leer, otro codigo de WinVerifyTrust): se
                  // acepta con aviso, como uno sin firma
};
struct AuthenticodeResult {
    AuthenticodeStatus status = AuthenticodeStatus::Unsupported;
    std::string publisher;  // el firmante (CN del certificado), si la hay
    std::string detail;     // el motivo, si no vale
};
// Sin conexion: la revocacion no se consulta y la cadena solo usa la cache.
AuthenticodeResult checkAuthenticode(const std::filesystem::path& file);
// Lo que checkAuthenticode decide con el codigo de WinVerifyTrust y el
// GetLastError de despues (aparte para poder probar cada caso). Sin firmante.
// Fuera de Windows: Unsupported.
AuthenticodeResult classifyAuthenticode(long status, unsigned long last_error);
const char* authenticodeStatusName(AuthenticodeStatus status);

}  // namespace cramion::update

#endif  // CRAMION_UPDATER_SIGNATURE_H
