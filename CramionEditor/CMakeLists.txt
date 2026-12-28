# CramionEditor: editor de escenas al estilo de Unity sobre CramionFX, con la
# interfaz en Dear ImGui (rama docking: paneles acoplables).
#
#   Escena (la vista del motor) | Jerarquia | Inspector | Render |
#   Estadisticas (perfilador de GPU) | Consola
#
# El ejecutable queda junto a cramion.exe (build/): comparte los shaders y la
# carpeta assets/ con las escenas.

include(FetchContent)

FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.92.9-docking
    GIT_SHALLOW TRUE
)
# ImGuizmo: gizmos de mover/rotar/escalar sobre la vista (fijado a un commit).
FetchContent_Declare(imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG 18cef5e031d8c6973d80284c67f60549fafd78c1
    # Solo sus fuentes: su CMakeLists (ejemplos) no se usa.
    SOURCE_SUBDIR no-cmake
)
FetchContent_MakeAvailable(imgui imguizmo)

# --- Android: libmain.so, el juego exportado (NativeActivity) ---
# El mismo player que en Windows (player/PlayerMain.cpp) sin el editor. La
# entrada de ImGui la da el propio player (tactil convertido a raton), asi
# que solo hace falta el backend de Vulkan.
if(ANDROID)
    add_library(cramion_imgui STATIC
        "${imgui_SOURCE_DIR}/imgui.cpp"
        "${imgui_SOURCE_DIR}/imgui_draw.cpp"
        "${imgui_SOURCE_DIR}/imgui_tables.cpp"
        "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp"
        "${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp"
    )
    target_include_directories(cramion_imgui SYSTEM PUBLIC
        "${imgui_SOURCE_DIR}"
        "${imgui_SOURCE_DIR}/backends"
        "${imgui_SOURCE_DIR}/misc/cpp"
    )
    target_link_libraries(cramion_imgui PUBLIC Cramion::FX)
    target_compile_options(cramion_imgui PRIVATE -O2 -w)

    add_library(main SHARED
        "${CMAKE_CURRENT_SOURCE_DIR}/player/PlayerMain.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/player/AndroidSupport.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/GraphicsConfig.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ImGuiLayer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/UiRenderer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/SplashWindow.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ProfilerOverlay.cpp"
    )
    target_include_directories(main PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(main PRIVATE Cramion::Core cramion_imgui android log)
    # La glue exporta ANativeActivity_onCreate: que el enlazador no la quite.
    target_link_options(main PRIVATE "-u" "ANativeActivity_onCreate")
    target_compile_options(main PRIVATE -Wall -Wextra)
    # El proceso aislado de los scripts de C++ (host/ScriptHost.cpp): un
    # ejecutable con nombre de .so para que Android lo deje en nativeLibraryDir,
    # el unico sitio desde el que una app puede ejecutar algo. El juego carga
    # alli lib/<abi>/libgame_scripts.so (los scripts compilados al exportar).
    add_executable(cramion_scripthost "${CMAKE_CURRENT_SOURCE_DIR}/host/ScriptHost.cpp")
    target_include_directories(cramion_scripthost PRIVATE "${CMAKE_SOURCE_DIR}/CramionCore/include" "${CMAKE_SOURCE_DIR}/CramionCore/sdk")
    target_link_libraries(cramion_scripthost PRIVATE dl)
    target_link_options(cramion_scripthost PRIVATE "-Wl,-z,max-page-size=16384")
    target_compile_options(cramion_scripthost PRIVATE -Wall -Wextra)
    set_target_properties(cramion_scripthost PROPERTIES OUTPUT_NAME "libcramion_scripthost" SUFFIX ".so")
    return()
endif()

# Dear ImGui + sus backends de Win32 y Vulkan. Las cabeceras de Vulkan y
# vulkan-1.lib vienen de CramionFX. En Linux no hay backend de plataforma: la
# entrada la da ImGuiLayer con los eventos de la ventana X11 (CramionDM).
add_library(cramion_imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/imgui_demo.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp"
    "${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp"
    "${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp"
)
target_include_directories(cramion_imgui SYSTEM PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
    "${imguizmo_SOURCE_DIR}/src"
    "${imgui_SOURCE_DIR}/misc/cpp"
)
target_link_libraries(cramion_imgui PUBLIC Cramion::FX)
if(WIN32)
    target_sources(cramion_imgui PRIVATE "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp")
    target_link_libraries(cramion_imgui PUBLIC dwmapi imm32)
endif()

# Bibliotecas del sistema de cada ejecutable (Windows / Linux).
if(WIN32)
    set(CRAMION_EDITOR_SYSTEM_LIBS comdlg32 shell32 ole32 gdiplus dbghelp ws2_32)
    set(CRAMION_PLAYER_SYSTEM_LIBS shell32 ole32 gdiplus dbghelp)
    set(CRAMION_SHELL_LIBS shell32)
else()
    find_package(X11 REQUIRED)
    find_package(Threads REQUIRED)
    # util: forkpty (terminal integrada); dl: dlopen; X11: portapapeles y ventana.
    set(CRAMION_EDITOR_SYSTEM_LIBS X11::X11 Threads::Threads util ${CMAKE_DL_LIBS})
    set(CRAMION_PLAYER_SYSTEM_LIBS X11::X11 Threads::Threads ${CMAKE_DL_LIBS})
    set(CRAMION_SHELL_LIBS "")
endif()
# Codigo de terceros: sin nuestros avisos y optimizado tambien en Debug.
target_compile_options(cramion_imgui PRIVATE -O2 -w)

file(GLOB CRAMION_EDITOR_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)

add_executable(CramionEditor ${CRAMION_EDITOR_SOURCES} "${CRAMION_ICON_RC}")
target_link_libraries(CramionEditor PRIVATE Cramion::Core cramion_imgui cramion_update ${CRAMION_EDITOR_SYSTEM_LIBS})
# Las escenas de demostracion (src/DemoScenes.h) las comparte con cramion.exe.
target_include_directories(CramionEditor PRIVATE "${CMAKE_SOURCE_DIR}/src")
set_target_properties(CramionEditor PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# En Release, aplicacion de ventana: sin la consola negra detras (los mensajes
# siguen en el panel Consola). En Debug se deja la consola para desarrollar.
if(WIN32 AND CMAKE_BUILD_TYPE STREQUAL "Release")
    set_target_properties(CramionEditor PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_options(CramionEditor PRIVATE "-Xlinker" "/entry:mainCRTStartup")
endif()
cramionfx_deploy(CramionEditor)

# Iconos del editor (assets/gizmos) junto al ejecutable, en editor_icons/.
# Si faltan alli, el editor los busca en la carpeta del codigo.
target_compile_definitions(CramionEditor PRIVATE
    CRAMION_EDITOR_ICON_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/assets/gizmos"
    CRAMION_EDITOR_LOGO_SOURCE="${CMAKE_SOURCE_DIR}/assets/icon.png"
    CRAMION_VERSION_STRING="${CRAMION_VERSION_FULL}")
# assets/ no esta en el repositorio: si falta, se avisa y el editor sale sin iconos.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/gizmos" AND EXISTS "${CMAKE_SOURCE_DIR}/assets/icon.png")
    add_custom_command(TARGET CramionEditor POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/assets/gizmos" "${CMAKE_BINARY_DIR}/editor_icons"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/assets/icon.png" "${CMAKE_BINARY_DIR}/editor_icons/logo.png"
        COMMENT "Copiando los iconos del editor")
else()
    message(WARNING "Cramion: faltan CramionEditor/assets/gizmos o assets/icon.png; "
                    "el editor se compila sin iconos (ver README.md, seccion Requisitos).")
endif()

# Biblioteca de suelos (assets/suelos) junto al ejecutable, en suelos/: las fotos
# que el generador de terreno copia al proyecto. Tampoco esta en el repositorio:
# sin ella, el generador usa sus texturas generadas.
set(CRAMION_GROUND_FOLDER "${CMAKE_CURRENT_SOURCE_DIR}/assets/suelos")
target_compile_definitions(CramionEditor PRIVATE CRAMION_EDITOR_GROUND_SOURCE="${CRAMION_GROUND_FOLDER}")
if(EXISTS "${CRAMION_GROUND_FOLDER}/FUENTES.txt")
    file(GLOB CRAMION_GROUND_FILES CONFIGURE_DEPENDS
        "${CRAMION_GROUND_FOLDER}/*.jpg" "${CRAMION_GROUND_FOLDER}/miniaturas/*.jpg" "${CRAMION_GROUND_FOLDER}/FUENTES.txt")
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/suelos.stamp"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CRAMION_GROUND_FOLDER}" "${CMAKE_BINARY_DIR}/suelos"
        COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_CURRENT_BINARY_DIR}/suelos.stamp"
        DEPENDS ${CRAMION_GROUND_FILES}
        COMMENT "Copiando la biblioteca de suelos")
    add_custom_target(cramion_ground DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/suelos.stamp")
    add_dependencies(CramionEditor cramion_ground)
else()
    message(WARNING "Cramion: falta CramionEditor/assets/suelos (la biblioteca de fotos del suelo): "
                    "el generador de terreno usara sus texturas generadas.")
endif()

# Plantillas del Hub junto al ejecutable, en plantillas/<id>: los scripts de C++
# de cada juego (templates/, en el repositorio) y sus modelos, texturas y
# sonidos (assets/plantillas/, que como los suelos no esta en el repositorio).
set(CRAMION_TEMPLATE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/templates")
set(CRAMION_TEMPLATE_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/assets/plantillas")
add_library(cramion_template_paths INTERFACE)
target_compile_definitions(cramion_template_paths INTERFACE
    CRAMION_EDITOR_TEMPLATE_SOURCE="${CRAMION_TEMPLATE_SOURCE}"
    CRAMION_EDITOR_TEMPLATE_ASSETS="${CRAMION_TEMPLATE_ASSETS}")
target_link_libraries(CramionEditor PRIVATE cramion_template_paths)
# (las plantillas tambien usan las fotos de los suelos)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/ProjectTemplates.cpp" PROPERTIES
    COMPILE_DEFINITIONS "CRAMION_EDITOR_GROUND_SOURCE=\"${CRAMION_GROUND_FOLDER}\"")
file(GLOB_RECURSE CRAMION_TEMPLATE_FILES CONFIGURE_DEPENDS
    "${CRAMION_TEMPLATE_SOURCE}/*" "${CRAMION_TEMPLATE_ASSETS}/*")
if(CRAMION_TEMPLATE_FILES)
    set(CRAMION_TEMPLATE_COPY "")
    foreach(folder "${CRAMION_TEMPLATE_SOURCE}" "${CRAMION_TEMPLATE_ASSETS}")
        if(EXISTS "${folder}")
            list(APPEND CRAMION_TEMPLATE_COPY COMMAND ${CMAKE_COMMAND} -E copy_directory "${folder}" "${CMAKE_BINARY_DIR}/plantillas")
        endif()
    endforeach()
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/plantillas.stamp"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${CMAKE_BINARY_DIR}/plantillas"
        ${CRAMION_TEMPLATE_COPY}
        COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_CURRENT_BINARY_DIR}/plantillas.stamp"
        DEPENDS ${CRAMION_TEMPLATE_FILES}
        COMMENT "Copiando las plantillas del Hub")
    add_custom_target(cramion_templates DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/plantillas.stamp")
    add_dependencies(CramionEditor cramion_templates)
endif()

target_compile_options(CramionEditor PRIVATE
    -Wall
    -Wextra
)

# Prueba de las miniaturas de modelos (consola, sin GPU).
add_executable(CramionPreviewTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/PreviewTests.cpp"
                                   "${CMAKE_CURRENT_SOURCE_DIR}/src/ModelPreviews.cpp")
target_link_libraries(CramionPreviewTests PRIVATE Cramion::Core)

# Prueba de la terminal integrada: emulador VT y pseudoconsola (consola).
add_executable(CramionTerminalTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/TerminalTests.cpp"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/src/Terminal.cpp")
target_include_directories(CramionTerminalTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(UNIX AND NOT ANDROID)
    target_link_libraries(CramionTerminalTests PRIVATE util)  # forkpty
endif()

# Prueba del autocompletado del editor de codigo (consola).
add_executable(CramionCompletionTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/CompletionTests.cpp"
                                      "${CMAKE_CURRENT_SOURCE_DIR}/src/CodeCompletion.cpp")
target_link_libraries(CramionCompletionTests PRIVATE Cramion::Core)

# Prueba de la edicion multiple del Inspector (consola).
add_executable(CramionMultiEditTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/MultiEditTests.cpp"
                                     "${CMAKE_CURRENT_SOURCE_DIR}/src/PropertyInspector.cpp"
                                     "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorTheme.cpp")
target_include_directories(CramionMultiEditTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionMultiEditTests PRIVATE Cramion::Core cramion_imgui)

# Prueba del historial de deshacer por diferencias (consola).
add_executable(CramionHistoryTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/HistoryTests.cpp"
                                   "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorHistory.cpp")
target_include_directories(CramionHistoryTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionHistoryTests PRIVATE Cramion::Core)
target_compile_options(CramionHistoryTests PRIVATE -Wall -Wextra)

# Prueba de las plantillas de proyecto (consola): crea, abre y juega cada una.
# (Template*.cpp: cada plantilla integrada en su archivo.)
file(GLOB CRAMION_TEMPLATE_BUILDERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/Template*.cpp")
add_executable(CramionTemplateTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/TemplateTests.cpp"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/src/ProjectTemplates.cpp"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/src/SystemUtil.cpp"
                                    ${CRAMION_TEMPLATE_BUILDERS})
target_include_directories(CramionTemplateTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionTemplateTests PRIVATE Cramion::Core cramion_update cramion_template_paths ${CRAMION_SHELL_LIBS})
# Las plantillas se juegan con sus scripts de C++ compilados de verdad.
target_compile_definitions(CramionTemplateTests PRIVATE
    CRAMION_SDK_DIR="${CMAKE_SOURCE_DIR}/CramionCore/sdk" CRAMION_BIN_DIR="${CMAKE_BINARY_DIR}"
    CRAMION_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")

# Cocina de las plantillas (tools/plantillas): modelos fuente a .crdata y clips
# a .cranim. Solo para quien prepara el material: ninja CramionCocina.
add_executable(CramionCocina EXCLUDE_FROM_ALL "${CMAKE_SOURCE_DIR}/tools/plantillas/cocina.cpp")
target_link_libraries(CramionCocina PRIVATE Cramion::Core)

# Crear un proyecto desde una plantilla sin abrir el editor (consola): capturas,
# medidas y servidores de compilacion.
add_executable(cramion_make_template "${CMAKE_CURRENT_SOURCE_DIR}/tools/MakeTemplate.cpp"
                                     "${CMAKE_CURRENT_SOURCE_DIR}/src/ProjectTemplates.cpp"
                                     "${CMAKE_CURRENT_SOURCE_DIR}/src/SystemUtil.cpp"
                                     ${CRAMION_TEMPLATE_BUILDERS})
target_include_directories(cramion_make_template PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(cramion_make_template PRIVATE Cramion::Core cramion_update cramion_template_paths ${CRAMION_SHELL_LIBS})

# Prueba del banner del juego a pantalla completa (consola): rectangulo de la
# imagen en cada proporcion de ventana y color del borde.
add_executable(CramionBannerTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/BannerTests.cpp")
target_include_directories(CramionBannerTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionBannerTests PRIVATE Cramion::Core)

# Prueba del servidor MCP (consola): contesta, y pararlo no espera a nadie.
add_executable(CramionMcpServerTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/McpServerTests.cpp"
                                     "${CMAKE_CURRENT_SOURCE_DIR}/src/McpServer.cpp")
target_include_directories(CramionMcpServerTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionMcpServerTests PRIVATE Cramion::Core)
if(WIN32)
    target_link_libraries(CramionMcpServerTests PRIVATE ws2_32)
endif()

# Prueba de las configuraciones de compilacion (consola): perfiles, game.ini
# y el icono escrito dentro de una copia del reproductor.
add_executable(CramionBuildConfigTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/BuildConfigTests.cpp"
                                       "${CMAKE_CURRENT_SOURCE_DIR}/src/BuildConfig.cpp"
                                       "${CMAKE_CURRENT_SOURCE_DIR}/src/ExportPack.cpp")  # 3.1: aviso del modo directo
target_include_directories(CramionBuildConfigTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionBuildConfigTests PRIVATE Cramion::Core ${CRAMION_SHELL_LIBS})

# Prueba de la exportacion a Android (consola): controles tactiles, ajustes,
# manifiesto y un APK real si hay Android SDK.
add_executable(CramionAndroidBuildTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/AndroidBuildTests.cpp"
                                        "${CMAKE_CURRENT_SOURCE_DIR}/src/AndroidBuild.cpp"
                                        "${CMAKE_CURRENT_SOURCE_DIR}/src/BuildConfig.cpp")
target_include_directories(CramionAndroidBuildTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionAndroidBuildTests PRIVATE Cramion::Core ${CRAMION_SHELL_LIBS})

# Prueba de la UX del editor (consola, sin ventana): seleccion por recuadro y
# ajustes de la vista de Escena, la Consola, el filtro de la Jerarquia, los
# atajos configurables y las preferencias / disposiciones (ROADMAP 3.4).
add_executable(CramionEditorUxTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/EditorUxTests.cpp"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/src/SceneSelectMath.cpp"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/src/ConsoleModel.cpp"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/src/HierarchyFilter.cpp"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorShortcuts.cpp"
                                    "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorPreferences.cpp")
target_include_directories(CramionEditorUxTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionEditorUxTests PRIVATE Cramion::Core cramion_imgui)
target_compile_options(CramionEditorUxTests PRIVATE -Wall -Wextra)

# Prueba del codigo C++ de los paquetes de la Store (consola): que es codigo,
# autores de confianza, la decision y la carpeta bloqueada sin compilar.
add_executable(CramionPackageCodeTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/PackageCodeTests.cpp"
                                       "${CMAKE_CURRENT_SOURCE_DIR}/src/PackageCode.cpp")
target_include_directories(CramionPackageCodeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionPackageCodeTests PRIVATE Cramion::Core)

# --- CramionServer: servidor dedicado sin ventana ni GPU (consola) ---
# Simula la escena (fisica, navegacion, scripts) a un ritmo fijo y abre la
# partida en red. Se copia junto al juego al exportar con "Servidor dedicado".
add_executable(CramionServer "${CMAKE_CURRENT_SOURCE_DIR}/server/ServerMain.cpp"
                             "${CMAKE_CURRENT_SOURCE_DIR}/server/ServerCrash.cpp")
target_link_libraries(CramionServer PRIVATE Cramion::Core)
set_target_properties(CramionServer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# Informes de cierre (server/ServerCrash.h): minidump y pila en Windows, backtrace/dladdr en Linux.
if(WIN32)
    target_link_libraries(CramionServer PRIVATE dbghelp shell32)
else()
    target_link_libraries(CramionServer PRIVATE ${CMAKE_DL_LIBS})
endif()

# --- CramionPlayer: el juego exportado (Archivo > Exportar juego) ---
# Banner del motor al abrir, la escena inicial y todos los sistemas del
# juego (sin el editor). Sin consola.
add_executable(CramionPlayer
    "${CMAKE_CURRENT_SOURCE_DIR}/player/PlayerMain.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/GraphicsConfig.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ImGuiLayer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/UiRenderer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/LoadingScreen.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/SplashWindow.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ProfilerOverlay.cpp"
    "${CRAMION_ICON_RC}")
target_include_directories(CramionPlayer PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionPlayer PRIVATE Cramion::Core cramion_imgui ${CRAMION_PLAYER_SYSTEM_LIBS})
set_target_properties(CramionPlayer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(WIN32)
    set_target_properties(CramionPlayer PROPERTIES WIN32_EXECUTABLE TRUE)
    target_link_options(CramionPlayer PRIVATE "-Xlinker" "/entry:mainCRTStartup")
endif()
target_compile_definitions(CramionPlayer PRIVATE
    CRAMION_EDITOR_ICON_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/assets/gizmos"
    CRAMION_EDITOR_LOGO_SOURCE="${CMAKE_SOURCE_DIR}/assets/icon.png")
cramionfx_deploy(CramionPlayer)
# El banner del motor junto a los ejecutables (lo copia la exportacion).
if(EXISTS "${CMAKE_SOURCE_DIR}/assets/bannerintro.png")
    add_custom_command(TARGET CramionPlayer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/assets/bannerintro.png" "${CMAKE_BINARY_DIR}/player_banner.png"
        COMMENT "Banner del juego exportado")
endif()
add_dependencies(CramionEditor CramionPlayer)
# Linux: las .so copiadas junto al juego exportado (Steam, escaladores) se
# buscan en la carpeta del ejecutable.
if(UNIX AND NOT ANDROID)
    set_target_properties(CramionPlayer CramionServer CramionEditor PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
endif()

# --- CramionMcp.exe: puente MCP por stdio (Claude Desktop y otros) hacia el ---
# servidor MCP del editor (http://127.0.0.1:7777/mcp).
add_executable(CramionMcp "${CMAKE_CURRENT_SOURCE_DIR}/mcp/McpBridge.cpp")
if(WIN32)
    target_link_libraries(CramionMcp PRIVATE ws2_32)
endif()
set_target_properties(CramionMcp PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
add_dependencies(CramionEditor CramionMcp)

# --- CramionScriptHost.exe: el proceso aislado de los scripts de C++ ---
# Carga la DLL de los scripts del juego y ejecuta sus eventos; si un script
# falla, cae este proceso y no el motor (ver CramionCore/scripting/CppScripts.h).
# Sin dependencias del motor: solo las cabeceras del canal y del SDK.
add_executable(CramionScriptHost "${CMAKE_CURRENT_SOURCE_DIR}/host/ScriptHost.cpp")
target_include_directories(CramionScriptHost PRIVATE "${CMAKE_SOURCE_DIR}/CramionCore/include" "${CMAKE_SOURCE_DIR}/CramionCore/sdk")
if(WIN32)
    target_link_libraries(CramionScriptHost PRIVATE dbghelp)
else()
    target_link_libraries(CramionScriptHost PRIVATE ${CMAKE_DL_LIBS})
endif()
target_compile_options(CramionScriptHost PRIVATE -Wall -Wextra)
set_target_properties(CramionScriptHost PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# El SDK (cabeceras y el arranque de la DLL) junto a los ejecutables, en sdk/:
# el editor compila con el y la exportacion lo usa.
# (en cada compilacion: un cambio solo en una cabecera del SDK tambien llega).
add_custom_target(cramion_sdk_copy ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CMAKE_SOURCE_DIR}/CramionCore/sdk" "${CMAKE_BINARY_DIR}/sdk"
    COMMENT "SDK de los scripts de C++")
add_dependencies(cramion_sdk_copy cramion_sdkgen)
add_dependencies(CramionScriptHost cramion_sdk_copy)
add_dependencies(CramionEditor CramionScriptHost)
add_dependencies(CramionPlayer CramionScriptHost)
add_dependencies(CramionCppScriptTests CramionScriptHost)
add_dependencies(CramionTemplateTests CramionScriptHost)
add_dependencies(cramion_minigolf CramionScriptHost)

# --- Compilador incluido para los scripts de C++ y su IntelliSense ---
# llvm-mingw (LLVM/clang + lld + libc++ + cabeceras de mingw-w64, todo
# redistribuible): clang++ compila la DLL de los scripts sin Visual Studio ni
# LLVM instalados y clangd da el IntelliSense del editor de codigo. Se baja una
# vez a %LOCALAPPDATA%/Cramion/downloads (compartido entre build y
# build-release) y se copia lo justo (x86_64) a <bin>/toolchain.
# En Linux los scripts usan el clang/clangd del sistema (sin descarga).
if(WIN32)
    set(_cramion_bundle_default ON)
else()
    set(_cramion_bundle_default OFF)
endif()
option(CRAMION_BUNDLE_TOOLCHAIN "Incluir clang/clangd (llvm-mingw) para los scripts de C++" ${_cramion_bundle_default})
if(CRAMION_BUNDLE_TOOLCHAIN)
    set(CRAMION_TOOLCHAIN_VERSION 20260922)
    set(_tc_name "llvm-mingw-${CRAMION_TOOLCHAIN_VERSION}-ucrt-x86_64")
    set(_tc_cache "$ENV{LOCALAPPDATA}/Cramion/downloads")
    set(_tc_zip "${_tc_cache}/${_tc_name}.zip")
    set(_tc_dir "${CMAKE_BINARY_DIR}/toolchain")
    set(_tc_stamp "${_tc_dir}/.cramion-${CRAMION_TOOLCHAIN_VERSION}-2")  # -2: con clang-format
    if(NOT EXISTS "${_tc_stamp}")
        if(NOT EXISTS "${_tc_zip}")
            message(STATUS "Descargando ${_tc_name} (unos 190 MB, una sola vez)...")
            file(DOWNLOAD
                "https://github.com/mstorsjo/llvm-mingw/releases/download/${CRAMION_TOOLCHAIN_VERSION}/${_tc_name}.zip"
                "${_tc_zip}.part"
                EXPECTED_HASH SHA256=e3ad77d117a4bea19a7a3b333341824d79a5a371004a10e25b8504e7b3047666
                STATUS _tc_status)
            list(GET _tc_status 0 _tc_code)
            if(_tc_code EQUAL 0)
                file(RENAME "${_tc_zip}.part" "${_tc_zip}")
            else()
                file(REMOVE "${_tc_zip}.part")
                message(WARNING "No se pudo descargar llvm-mingw (${_tc_status}): los scripts de C++ usaran el clang o Visual Studio del sistema.")
            endif()
        endif()
        if(EXISTS "${_tc_zip}")
            message(STATUS "Preparando el compilador de los scripts de C++ en ${_tc_dir}...")
            file(REMOVE_RECURSE "${_tc_dir}" "${CMAKE_BINARY_DIR}/_toolchain_extract")
            file(ARCHIVE_EXTRACT INPUT "${_tc_zip}" DESTINATION "${CMAKE_BINARY_DIR}/_toolchain_extract"
                PATTERNS
                    "${_tc_name}/LICENSE.TXT"
                    "${_tc_name}/bin/clang++.exe" "${_tc_name}/bin/clang.exe" "${_tc_name}/bin/clang-[0-9]*.exe"
                    "${_tc_name}/bin/x86_64-w64-mingw32-clang++.exe" "${_tc_name}/bin/ld.lld.exe" "${_tc_name}/bin/clangd.exe"
                    "${_tc_name}/bin/clang-format.exe"
                    "${_tc_name}/bin/libLLVM-*.dll" "${_tc_name}/bin/libclang-cpp.dll" "${_tc_name}/bin/libc++.dll"
                    "${_tc_name}/bin/libunwind.dll" "${_tc_name}/bin/libwinpthread-1.dll"
                    "${_tc_name}/bin/x86_64-*.cfg" "${_tc_name}/bin/mingw32-common.cfg"
                    "${_tc_name}/lib/clang/*/include/*" "${_tc_name}/lib/clang/*/lib/windows/libclang_rt.builtins-x86_64.a"
                    "${_tc_name}/include/*" "${_tc_name}/x86_64-w64-mingw32/lib/*")
            file(RENAME "${CMAKE_BINARY_DIR}/_toolchain_extract/${_tc_name}" "${_tc_dir}" RESULT _tc_rename)
            file(REMOVE_RECURSE "${CMAKE_BINARY_DIR}/_toolchain_extract")
            if(_tc_rename EQUAL 0)
                file(WRITE "${_tc_stamp}" "${_tc_name}\n")
            else()
                # Un editor abierto tiene clangd.exe en uso: se reintenta en la proxima configuracion.
                message(WARNING "No se pudo preparar ${_tc_dir} (${_tc_rename}): cierra el editor (clangd en uso) y vuelve a compilar.")
            endif()
        endif()
    endif()
endif()

# Prueba de los informes de cierre del servidor dedicado (consola): se lanza a
# si misma como hijo sin ventana, se cae de varias formas y mira el informe.
add_executable(CramionServerCrashTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/ServerCrashTests.cpp"
                                       "${CMAKE_CURRENT_SOURCE_DIR}/server/ServerCrash.cpp")
target_include_directories(CramionServerCrashTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/server")
if(WIN32)
    target_link_libraries(CramionServerCrashTests PRIVATE dbghelp)
else()
    target_link_libraries(CramionServerCrashTests PRIVATE ${CMAKE_DL_LIBS})
endif()

# Prueba de "Jugar en red" (consola): mosaico de ventanas, argumentos del
# servidor y de los jugadores y la linea de ordenes (sin lanzar procesos).
add_executable(CramionMultiPlayTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/MultiPlayTests.cpp"
                                     "${CMAKE_CURRENT_SOURCE_DIR}/src/EditorMultiPlay.cpp")
target_include_directories(CramionMultiPlayTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(WIN32)
    target_link_libraries(CramionMultiPlayTests PRIVATE shell32)  # CommandLineToArgvW (ida y vuelta)
endif()

# cramion_pack_tool (consola, 3.1): exporta un proyecto para Windows sin abrir
# el editor, con el mismo paquete que Archivo > Exportar juego (ExportPack.cpp).
# Para medir y probar el juego exportado (paquete sin descomprimir).
add_executable(cramion_pack_tool "${CMAKE_CURRENT_SOURCE_DIR}/tools/PackTool.cpp"
                                 "${CMAKE_CURRENT_SOURCE_DIR}/src/ExportPack.cpp"
                                 "${CMAKE_CURRENT_SOURCE_DIR}/src/BuildConfig.cpp")
target_include_directories(cramion_pack_tool PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(cramion_pack_tool PRIVATE Cramion::Core ${CRAMION_SHELL_LIBS})
set_target_properties(cramion_pack_tool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# El relieve de la plantilla del coche (tools/auto): solo se compila si se pide.
add_executable(cramion_auto_relieve EXCLUDE_FROM_ALL "${CMAKE_CURRENT_SOURCE_DIR}/tools/auto/relieve.cpp")
target_link_libraries(cramion_auto_relieve PRIVATE Cramion::Core ${CRAMION_SHELL_LIBS})
set_target_properties(cramion_auto_relieve PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
