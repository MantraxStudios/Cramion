# CramionUpdater: el actualizador de Cramion.
#
#   cramion_update       libreria comun (buscar la version nueva en GitHub,
#                        descargar, descomprimir el zip, instalar con vuelta
#                        atras, guardar y cerrar los editores abiertos). La usan
#                        el actualizador y el editor (Hub y aviso).
#   CramionUpdater.exe   aplicacion aparte con su propia interfaz (Win32 +
#                        Direct3D 11 + Dear ImGui: no depende de Vulkan).
#   crfirma.exe          claves, firma y comprobacion Ed25519 de las releases
#                        (la usa cmake/PackageRelease.cmake con CRAMION_SIGN_KEY).
#   CramionUpdateTests   prueba de consola (versiones, feed, zip, instalacion,
#                        firma Ed25519 y Authenticode).
#
# Se anade despues de CramionEditor: reutiliza las fuentes de Dear ImGui y stb
# que descargan el editor y CramionFX.

include(FetchContent)
FetchContent_GetProperties(imgui)
FetchContent_GetProperties(stb)

# Monocypher 4.0.2 (Loup Vaillant, CC0-1.0 o BSD-2-Clause, version fijada con
# su SHA-256): Ed25519 del RFC 8032 (optional/monocypher-ed25519.c) para la
# firma de las releases (Signature.h). Solo sus dos .c (sin su makefile: el
# SOURCE_SUBDIR no tiene CMakeLists), sin avisos y siempre optimizado.
FetchContent_Declare(monocypher
    URL https://github.com/LoupVaillant/Monocypher/archive/refs/tags/4.0.2.tar.gz
    URL_HASH SHA256=bc1ca30b1b2654e4e7daf2492c0d204200e55137f23fda6b7142fd7d523bd6b4
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _sin_cmake
)
FetchContent_MakeAvailable(monocypher)
add_library(cramion_monocypher STATIC
    "${monocypher_SOURCE_DIR}/src/monocypher.c"
    "${monocypher_SOURCE_DIR}/src/optional/monocypher-ed25519.c")
target_include_directories(cramion_monocypher SYSTEM PUBLIC
    "${monocypher_SOURCE_DIR}/src" "${monocypher_SOURCE_DIR}/src/optional")
target_compile_options(cramion_monocypher PRIVATE -O2 -w)

add_library(cramion_update STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Update.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Signature.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Inflate.cpp")
target_include_directories(cramion_update PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(cramion_update PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(cramion_update SYSTEM PRIVATE "${stb_SOURCE_DIR}")
if(WIN32)
    # wintrust/crypt32: la firma Authenticode de los .exe del paquete (si la traen).
    target_link_libraries(cramion_update PUBLIC nlohmann_json::nlohmann_json winhttp bcrypt shell32 ole32 wintrust crypt32)
else()
    # Linux: HTTPS con curl (proceso aparte) y SHA-256 propio.
    target_link_libraries(cramion_update PUBLIC nlohmann_json::nlohmann_json)
endif()
target_link_libraries(cramion_update PRIVATE cramion_monocypher)
target_compile_definitions(cramion_update PRIVATE CRAMION_VERSION_STRING="${CRAMION_VERSION_FULL}")
target_compile_options(cramion_update PRIVATE -Wall -Wextra)
# stb (Inflate.cpp) sin avisos.
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/Inflate.cpp" PROPERTIES COMPILE_OPTIONS "-w")
add_library(Cramion::Update ALIAS cramion_update)

# crfirma: generar el par de claves, firmar y comprobar (consola). Junto a
# los .exe del build: PackageRelease.cmake lo llama para firmar el zip.
add_executable(crfirma "${CMAKE_CURRENT_SOURCE_DIR}/tools/FirmaMain.cpp")
target_link_libraries(crfirma PRIVATE cramion_update)
set_target_properties(crfirma PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_compile_options(crfirma PRIVATE -Wall -Wextra)

# El actualizador (interfaz Win32 + Direct3D 11) es solo de Windows; en
# Linux el editor usa la libreria y la prueba de consola.
if(WIN32)
# Dear ImGui con los backends de Win32 y Direct3D 11 (sin Vulkan).
add_library(cramion_imgui_dx11 STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp")
target_include_directories(cramion_imgui_dx11 SYSTEM PUBLIC "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends")
target_link_libraries(cramion_imgui_dx11 PUBLIC d3d11 dxgi d3dcompiler dwmapi imm32)
target_compile_options(cramion_imgui_dx11 PRIVATE -O2 -w)

add_executable(CramionUpdater "${CMAKE_CURRENT_SOURCE_DIR}/src/UpdaterMain.cpp" "${CRAMION_ICON_RC}")
target_include_directories(CramionUpdater PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionUpdater PRIVATE cramion_update cramion_imgui_dx11)
set_target_properties(CramionUpdater PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}" WIN32_EXECUTABLE TRUE)
target_link_options(CramionUpdater PRIVATE "-Xlinker" "/entry:mainCRTStartup")
target_compile_options(CramionUpdater PRIVATE -Wall -Wextra)
add_dependencies(CramionEditor CramionUpdater)
endif()

# Prueba de consola. El zip de prueba se crea al configurar.
set(_update_fixture "${CMAKE_CURRENT_BINARY_DIR}/fixture")
file(REMOVE_RECURSE "${_update_fixture}")
file(WRITE "${_update_fixture}/pkg/Cramion-9.9.9-win64/CramionEditor.exe" "editor nuevo")
file(WRITE "${_update_fixture}/pkg/Cramion-9.9.9-win64/CramionUpdater.exe" "actualizador nuevo")
file(WRITE "${_update_fixture}/pkg/Cramion-9.9.9-win64/shaders/mesh.vert.spv" "shader nuevo")
file(WRITE "${_update_fixture}/pkg/Cramion-9.9.9-win64/docs/manual/index.html" "<html>manual nuevo</html>")
string(REPEAT "Cramion comprime bien este texto repetido. " 400 _update_big)
file(WRITE "${_update_fixture}/pkg/Cramion-9.9.9-win64/README.md" "${_update_big}")
# Como el paquete de verdad (cmake/PackageRelease.cmake): carpeta de primer nivel.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E tar cf "${_update_fixture}/Cramion-win64.zip" --format=zip "Cramion-9.9.9-win64"
    WORKING_DIRECTORY "${_update_fixture}/pkg")
add_executable(CramionUpdateTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/UpdateTests.cpp")
target_link_libraries(CramionUpdateTests PRIVATE cramion_update)
# El cmake.exe oficial viene firmado (Authenticode de Kitware): sirve para
# probar la comprobacion de una firma buena y de una rota (se salta si no).
target_compile_definitions(CramionUpdateTests PRIVATE
    CRAMION_UPDATE_FIXTURE="${_update_fixture}"
    CRAMION_VERSION_STRING="${CRAMION_VERSION_FULL}"
    CRAMION_SIGNED_SAMPLE="${CMAKE_COMMAND}")
