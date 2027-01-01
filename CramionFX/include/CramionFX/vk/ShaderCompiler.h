#ifndef CRAMION_VK_SHADER_COMPILER_H
#define CRAMION_VK_SHADER_COMPILER_H

// Compilacion de GLSL a SPIR-V mientras el motor corre (shaders de superficie
// del usuario, .crshader). Usa shaderc_shared.dll (Vulkan SDK), que se carga
// la primera vez que hace falta: si no esta junto al ejecutable, compile()
// devuelve false con el motivo y el resto del motor sigue igual.
//
// Compilar uno cuesta decimas de segundo y del mismo GLSL sale siempre lo mismo, asi que
// se compila una vez y se guarda:
//
//   - En el editor, en la cache del proyecto (Library/Cache/Spirv).
//   - Al exportar va en el paquete (SpirvCache/): el juego no compila nada al cargar.
//   - Lo que no este ahi, en la cache del usuario.
//
// El nombre sale del GLSL entero, con las plantillas del motor ya dentro: si cambia el
// .crshader o el motor, es otro archivo. Sin carpetas (pruebas y herramientas) no se lee
// ni se guarda nada. Para comparar, CRAMION_SPIRV_CACHE=0 (sin cache) o
// CRAMION_SPIRV_CACHE=<carpeta> (otra, y sin los del paquete).

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cramion::gfx::shaders {

enum class Stage { Vertex, Fragment };

// `name` sale en los errores (archivo:linea: error). Optimiza para
// rendimiento y apunta a Vulkan 1.3, como los shaders del motor. Desde cualquier
// hilo, varios a la vez.
bool compile(const std::string& source, Stage stage, const std::string& name, std::vector<std::uint32_t>& spirv,
             std::string& error);

// Si se puede compilar (la DLL esta y carga).
bool compilerAvailable();

// Donde se busca y se guarda lo compilado. Vacia = no se guarda.
void setSpirvCacheFolder(const std::filesystem::path& folder);
// Lo que trae el juego exportado (solo lectura; puede estar dentro del .crpack).
// Vacia = nada.
void setShippedSpirvFolder(const std::filesystem::path& folder);

// Exportar: deja el SPIR-V en `folder` con el nombre que buscara el juego (`file`),
// compilandolo si hace falta.
bool shipSpirv(const std::string& source, Stage stage, const std::string& name, const std::filesystem::path& folder,
               std::filesystem::path& file, std::string& error);

// Cuantos han salido de cada sitio desde que empezo el programa, y los segundos (de CPU,
// sumando hilos) que costaron los que hubo que compilar.
struct SpirvCacheStats {
    std::uint32_t shipped = 0;
    std::uint32_t cached = 0;
    std::uint32_t compiled = 0;
    float seconds = 0.0f;
};
SpirvCacheStats spirvCacheStats();

}  // namespace cramion::gfx::shaders

#endif  // CRAMION_VK_SHADER_COMPILER_H
