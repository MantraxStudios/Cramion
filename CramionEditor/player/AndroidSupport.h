#ifndef CRAMION_PLAYER_ANDROID_SUPPORT_H
#define CRAMION_PLAYER_ANDROID_SUPPORT_H

// Lo que el player necesita de Android ademas de la ventana (CramionDM):
// leer los assets del APK, la carpeta de datos, los logs a logcat y los
// crashes. Solo se compila en Android.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

struct AAssetManager;

namespace cramion::android {

// Carpeta de datos internos de la app (localDataFolder, partidas, caches).
void setDataRoot(const std::filesystem::path& folder);
const std::filesystem::path& dataRoot();

// cout/cerr a logcat (etiqueta "Cramion") y a un archivo.
void redirectLogs(const std::filesystem::path& file);

// Assets del APK (carpeta assets/). Rutas con '/', sin "assets/".
void setAssetManager(AAssetManager* manager);
bool assetExists(const std::string& name);
std::uint64_t assetSize(const std::string& name);
// Los archivos directos de una carpeta (sin subcarpetas: el APK no las lista).
std::vector<std::string> assetFolder(const std::string& folder);
using CopyProgress = std::function<void(std::uint64_t done, std::uint64_t total)>;
bool extractAsset(const std::string& name, const std::filesystem::path& to, const CopyProgress& progress,
                  std::string* error);

// Un asset guardado sin comprimir en el APK como trozo de un archivo que se
// puede abrir (/proc/self/fd/N desde `offset`, `length` bytes): se lee sin
// copiarlo. false si esta comprimido.
struct AssetRange {
    std::filesystem::path path;
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    int fd = -1;
};
bool openAssetRange(const std::string& name, AssetRange& range);
void closeAssetRange(AssetRange& range);

// Memoria baja: lee (cada 2 s como mucho) el ultimo aviso onTrimMemory del
// sistema al proceso y, si cambia, lo pasa a memory::notifyTrimMemory.
// Devuelve el nivel nuevo (0 si nada). `java_vm`: la JavaVM de la actividad.
// Con installMemoryCallbacks hecho no hace nada (llegan solos).
int pollMemoryPressure(void* java_vm);

// onTrimMemory / onLowMemory al momento: carga la clase Java
// org.cramion.MemoryCallbacks (dex incrustado, InMemoryDexClassLoader, API
// 26) y la registra en la aplicacion (registerComponentCallbacks); sus
// metodos nativos llaman a memory::notifyTrimMemory / notifyLowMemory. Una
// vez por proceso; false si no se pudo (se sigue con pollMemoryPressure) o
// si la CVar memory.TrimCallbacks esta apagada. `activity`: el jobject de la
// NativeActivity (ANativeActivity::clazz).
bool installMemoryCallbacks(void* java_vm, void* activity);
bool memoryCallbacksInstalled();

}  // namespace cramion::android

#endif  // CRAMION_PLAYER_ANDROID_SUPPORT_H
