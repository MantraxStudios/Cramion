# CramionCore: la capa de juego sobre CramionFX, como el "runtime" de Unity.
#
#   CramionAssets (Cramion::Assets)  proyectos, assets .crdata con UUID,
#                                    importador y base de datos de assets
#   CramionCore   (Cramion::Core)    ECS (EnTT), componentes (Transform,
#                                    MeshRenderer, Animator, Light, Camera,
#                                    PostProcessing...), escenas .crscene, el
#                                    puente con el renderizador y la fisica
#                                    (Jolt Physics: cuerpos, colliders,
#                                    eventos, triggers, raycasts, capas y
#                                    particulas que chocan)
#
# Uso:
#   add_subdirectory(CramionDM)
#   add_subdirectory(CramionFX)
#   add_subdirectory(CramionCore)
#   target_link_libraries(mi_juego PRIVATE Cramion::Core)
#
# Estructura:
#   include/CramionCore/Uuid.h
#   include/CramionCore/asset/     (contrato: AssetTypes, AssetDatabase,
#                                   AssetManager, Importer)
#   include/CramionCore/project/   (contrato: Project)
#   include/CramionCore/...        ECS, componentes, escena, reflexion
#   src/asset/  src/project/       -> CramionAssets
#   src/ (el resto)                -> CramionCore

cmake_minimum_required(VERSION 3.21)

include(FetchContent)

# EnTT: ECS por "sparse sets": cada tipo de componente en su propio pool de
# memoria contigua. Solo cabeceras.
FetchContent_Declare(entt
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG v3.16.0
    GIT_SHALLOW TRUE
)
# JSON para escenas, proyectos y ajustes (solo cabeceras).
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(entt nlohmann_json)

# Jolt Physics: el motor de fisica (cuerpos rigidos, colliders, sensores,
# consultas). Libreria estatica; su CMake esta en Build/. Sin tests, ejemplos
# ni visor, y sin tocar las opciones de compilacion del resto del proyecto.
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED ON CACHE BOOL "" FORCE)
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG v5.3.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR Build
)
FetchContent_MakeAvailable(JoltPhysics)
set_target_properties(Jolt PROPERTIES SYSTEM TRUE)
# Optimizado tambien en Debug (como assimp): la simulacion sin optimizar va
# muy lenta y no hace falta depurar su interior.
target_compile_options(Jolt PRIVATE -O2 -w)

# --- Audio (miniaudio) ---------------------------------------------------------
# miniaudio: audio 2D/3D (WAV, MP3, FLAC y OGG con stb_vorbis). Sin su
# CMakeLists (SOURCE_SUBDIR inexistente).
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG 0.11.26
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR _sin_cmake
)
FetchContent_MakeAvailable(miniaudio)

# Recast/Detour: la navegacion (la misma biblioteca que usa Unreal). Recast
# genera la malla, Detour la consulta y DetourCrowd mueve a los agentes.
# Referencias de 64 bits: mundos grandes con muchas baldosas.
set(RECASTNAVIGATION_DEMO OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_TESTS OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_EXAMPLES OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_DT_POLYREF64 ON CACHE BOOL "" FORCE)
FetchContent_Declare(recastnavigation
    GIT_REPOSITORY https://github.com/recastnavigation/recastnavigation.git
    GIT_TAG v1.6.0
    GIT_SHALLOW TRUE
)
# Su CMakeLists pide cmake_minimum_required(3.0), que CMake 4 ya no acepta.
set(CRAMION_SAVED_POLICY_MINIMUM "${CMAKE_POLICY_VERSION_MINIMUM}")
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
FetchContent_MakeAvailable(recastnavigation)
set(CMAKE_POLICY_VERSION_MINIMUM "${CRAMION_SAVED_POLICY_MINIMUM}")
foreach(target Recast Detour DetourCrowd DetourTileCache DebugUtils)
    if(TARGET ${target})
        set_target_properties(${target} PROPERTIES SYSTEM TRUE)
        # Optimizado tambien en Debug (como Jolt): generar baldosas sin
        # optimizar es muchas veces mas lento.
        target_compile_options(${target} PRIVATE -O2 -w)
    endif()
endforeach()

add_library(cramion_miniaudio STATIC "${CMAKE_CURRENT_SOURCE_DIR}/src/audio/miniaudio_impl.c")
target_include_directories(cramion_miniaudio PUBLIC "${miniaudio_SOURCE_DIR}")
target_compile_options(cramion_miniaudio PRIVATE -O2 -w)

# zstd: compresion de los paquetes .crpack del juego exportado. Solo la
# biblioteca estatica (su CMake esta en build/cmake).
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZSTD_LEGACY_SUPPORT OFF CACHE BOOL "" FORCE)
set(ZSTD_MULTITHREAD_SUPPORT OFF CACHE BOOL "" FORCE)
FetchContent_Declare(zstd
    URL https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR build/cmake
)
FetchContent_MakeAvailable(zstd)
target_compile_options(libzstd_static PRIVATE -O2 -w)

# ENet: red por UDP (mensajes fiables y no fiables, conexiones, ping) para el
# multijugador (net/Network). Libreria estatica pequena en C.
FetchContent_Declare(enet
    GIT_REPOSITORY https://github.com/lsalzman/enet.git
    GIT_TAG v1.3.18
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(enet)
target_compile_options(enet PRIVATE -O2 -w)

# --- CramionCrwPack ----------------------------------------------------------
# Paquetes .crwpack de la Cramion Store (crwpack/CrwPack.h): solo zstd y JSON,
# sin el renderizador, para que la herramienta de consola compile en segundos.
add_library(CramionCrwPack STATIC "${CMAKE_CURRENT_SOURCE_DIR}/src/crwpack/CrwPack.cpp")
add_library(Cramion::CrwPack ALIAS CramionCrwPack)
target_include_directories(CramionCrwPack PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(CramionCrwPack PRIVATE "${zstd_SOURCE_DIR}/lib")
target_link_libraries(CramionCrwPack PUBLIC nlohmann_json::nlohmann_json PRIVATE libzstd_static)
target_compile_options(CramionCrwPack PRIVATE -Wall -Wextra)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(CramionCrwPack PUBLIC Threads::Threads)
endif()

# crwpack: empaquetar, extraer, listar y verificar .crwpack desde la consola.
if(NOT ANDROID)
add_executable(crwpack "${CMAKE_CURRENT_SOURCE_DIR}/tools/CrwPackTool.cpp")
target_link_libraries(crwpack PRIVATE Cramion::CrwPack)
target_compile_options(crwpack PRIVATE -Wall -Wextra)
# Junto a los demas ejecutables (el zip de la release lo lleva).
set_target_properties(crwpack PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endif()

# --- CramionAssets -----------------------------------------------------------

file(GLOB_RECURSE CRAMION_ASSETS_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/asset/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/project/*.cpp"
)
# El desenvuelto de las UV de lightmap (xatlas) es solo del editor: Android
# no lo compila (PLAN-LIGHTMAPS.md 1.1).
if(ANDROID)
    list(FILTER CRAMION_ASSETS_SOURCES EXCLUDE REGEX "LightmapUnwrap\\.cpp$")
endif()
add_library(CramionAssets STATIC ${CRAMION_ASSETS_SOURCES})
add_library(Cramion::Assets ALIAS CramionAssets)
target_include_directories(CramionAssets PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(CramionAssets
    PUBLIC Cramion::FX
    PRIVATE nlohmann_json::nlohmann_json assimp libzstd_static
)
target_include_directories(CramionAssets PRIVATE "${zstd_SOURCE_DIR}/lib")
target_compile_options(CramionAssets PRIVATE -Wall -Wextra)

# xatlas (Jonathan Young, MIT; vendor/xatlas, commit f700c77 de Godot): las UV
# de lightmap automaticas. Codigo de terceros: sin avisos, siempre optimizado y
# sin sus hilos (el paralelismo lo pone el horneado). Mismo patron que bc7enc.
if(NOT ANDROID)
    target_sources(CramionAssets PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vendor/xatlas/xatlas.cpp")
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/vendor/xatlas/xatlas.cpp"
        PROPERTIES COMPILE_OPTIONS "-O2;-w" COMPILE_DEFINITIONS "XA_MULTITHREADED=0")
    target_include_directories(CramionAssets SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vendor/xatlas")
    target_compile_definitions(CramionAssets PUBLIC CRAMION_HAS_LIGHTMAP_UNWRAP=1)
endif()

# Herramienta de consola de los assets: crea un proyecto temporal, importa
# modelos y un cielo, y los vuelve a cargar (cramion_asset_tool --help).
if(WIN32)
    target_link_libraries(CramionAssets PRIVATE shell32 ole32)
endif()
if(NOT ANDROID)
# Importer.cpp registra CVars (asset.fbx.Loader, asset.import.BlendShapes):
# la herramienta no enlaza CramionCore, asi que lleva su propio registro.
add_executable(cramion_asset_tool "${CMAKE_CURRENT_SOURCE_DIR}/tools/AssetTool.cpp"
                                  "${CMAKE_CURRENT_SOURCE_DIR}/src/cvar/CVar.cpp")
target_link_libraries(cramion_asset_tool PRIVATE Cramion::Assets nlohmann_json::nlohmann_json)
target_compile_options(cramion_asset_tool PRIVATE -Wall -Wextra)
endif()

# --- CramionCore -------------------------------------------------------------

file(GLOB_RECURSE CRAMION_CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
list(FILTER CRAMION_CORE_SOURCES EXCLUDE REGEX "/src/(asset|project|crwpack)/")
# El lightmapper (horneado por texel de UV2) es del editor: en Android no.
if(ANDROID)
    list(FILTER CRAMION_CORE_SOURCES EXCLUDE REGEX "/src/lighting/Lightmapper")
endif()

# Los objetos del ECS se compilan aparte (OBJECT) y solo con las cabeceras de
# los assets: asi se pueden compilar aunque CramionAssets este a medias.
add_library(CramionCoreObjects OBJECT ${CRAMION_CORE_SOURCES})
target_include_directories(CramionCoreObjects PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(CramionCoreObjects PUBLIC Cramion::FX EnTT::EnTT nlohmann_json::nlohmann_json
    PRIVATE Jolt cramion_miniaudio RecastNavigation::Recast RecastNavigation::Detour
            RecastNavigation::DetourCrowd)
target_include_directories(CramionCoreObjects PRIVATE "${enet_SOURCE_DIR}/include")
# zstd: el .crrefl de las sondas de reflexion (lighting/ReflectionProbes.cpp); la
# biblioteca llega por Cramion::Assets.
target_include_directories(CramionCoreObjects PRIVATE "${zstd_SOURCE_DIR}/lib")
# SDK de los scripts de C++ (cramion/CppProtocol.h lo comparten motor y juegos).
target_include_directories(CramionCoreObjects PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/sdk")
target_compile_options(CramionCoreObjects PRIVATE -Wall -Wextra)
# Los objetos solo ven las cabeceras de los assets (no enlazan CramionAssets):
# la definicion del desenvuelto de UV de lightmap se repite aqui.
if(NOT ANDROID)
    target_compile_definitions(CramionCoreObjects PUBLIC CRAMION_HAS_LIGHTMAP_UNWRAP=1)
endif()

# Debug agil: lo que se ejecuta en cada frame con muchos objetos (sync del
# render, ECS, fisica, particulas) y el JSON de las escenas y del deshacer se
# optimizan tambien en Debug, como los cargadores de CramionFX. Sin esto, el
# editor en Debug cae a ~40 FPS con unos cientos de objetos. OFF para poder
# depurar esos archivos paso a paso.
option(CRAMION_FAST_DEBUG "Optimizar en Debug el codigo caliente de CramionCore" ON)
if(CRAMION_FAST_DEBUG)
    set_source_files_properties(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/RenderSync.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/World.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/SceneSerializer.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/MathUtil.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/physics/PhysicsSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/physics/Particles.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/navigation/NavigationSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/voxel/Generator.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/voxel/Mesher.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/voxel/VoxelSystem.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/voxel/TextureGen.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/foliage/Foliage.cpp"
        TARGET_DIRECTORY CramionCoreObjects
        PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>"
    )
endif()

add_library(CramionCore STATIC $<TARGET_OBJECTS:CramionCoreObjects>)
add_library(Cramion::Core ALIAS CramionCore)
target_include_directories(CramionCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}/sdk")
target_link_libraries(CramionCore
    PUBLIC Cramion::Assets Cramion::CrwPack Cramion::FX EnTT::EnTT nlohmann_json::nlohmann_json
    PRIVATE Jolt cramion_miniaudio RecastNavigation::Recast RecastNavigation::Detour
            RecastNavigation::DetourCrowd enet
)

if(WIN32)
    # bcrypt: bytes aleatorios del sistema (net/Encoding: claves y mascaras de WebSocket).
    target_link_libraries(CramionCore PRIVATE ws2_32 winmm winhttp bcrypt)
    # Video (src/video/decoders, entra por el GLOB de src/): D3D11 para la
    # decodificacion por hardware de Media Foundation y COM (ole32). mfplat.dll
    # y mfreadwrite.dll NO se enlazan: se cargan con LoadLibrary al abrir un
    # video (en Windows N/KN sin Media Feature Pack el editor y el juego
    # arrancan y el video da un error claro). Sus GUID se definen en
    # MfCommon.h (initguid), asi que tampoco hace falta mfuuid.
    target_link_libraries(CramionCore PRIVATE ole32 d3d11 dxgi)
elseif(ANDROID)
    # miniaudio (AAudio/OpenSL por dlopen) y el log del sistema.
    # mediandk: el video de Android (src/video/decoders/MediaCodecDecoder.cpp:
    # AMediaExtractor, AMediaCodec y AImageReader). Lo de Android 9+
    # (AMediaDataSource para https://) se busca con dlsym.
    target_link_libraries(CramionCore PRIVATE android log OpenSLES dl mediandk)
endif()

# Video, backend FFmpeg opcional (src/video/decoders/FfmpegDecoder.cpp): RTSP,
# RTMP y DASH en todas las plataformas, HLS en Android y Linux, y todo el video
# en Linux. Apagado por defecto: FFmpeg (5.1 o mas nuevo) no va incluido y sus
# bibliotecas (LGPL/GPL segun como se compilaran) hay que repartirlas con el
# editor y con cada juego exportado. Se busca con pkg-config (libavformat,
# libavcodec, libavutil, libswscale) o en CRAMION_FFMPEG_ROOT (include/ y lib/,
# p. ej. una compilacion "shared" de FFmpeg para Windows o para el ABI de Android).
option(CRAMION_WITH_FFMPEG "Video: backend FFmpeg para RTSP/RTMP/DASH (y HLS fuera de Windows)" OFF)
if(CRAMION_WITH_FFMPEG)
    set(CRAMION_FFMPEG_ROOT "" CACHE PATH "Carpeta de FFmpeg (include/ y lib/) si no se encuentra con pkg-config")
    set(_cramion_ffmpeg_libs "")
    if(NOT CRAMION_FFMPEG_ROOT)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(CRAMION_FFMPEG QUIET IMPORTED_TARGET
                              "libavformat>=59.27.100" "libavcodec>=59.37.100" libavutil libswscale)
            if(CRAMION_FFMPEG_FOUND)
                set(_cramion_ffmpeg_libs PkgConfig::CRAMION_FFMPEG)
            endif()
        endif()
    endif()
    if(NOT _cramion_ffmpeg_libs)
        find_path(CRAMION_FFMPEG_INCLUDE_DIR libavformat/avformat.h
                  HINTS "${CRAMION_FFMPEG_ROOT}/include" NO_CMAKE_FIND_ROOT_PATH)
        set(_cramion_ffmpeg_missing "")
        foreach(_lib avformat avcodec avutil swscale)
            find_library(CRAMION_FFMPEG_${_lib}_LIBRARY NAMES ${_lib}
                         HINTS "${CRAMION_FFMPEG_ROOT}/lib" NO_CMAKE_FIND_ROOT_PATH)
            if(CRAMION_FFMPEG_${_lib}_LIBRARY)
                list(APPEND _cramion_ffmpeg_libs "${CRAMION_FFMPEG_${_lib}_LIBRARY}")
            else()
                list(APPEND _cramion_ffmpeg_missing ${_lib})
            endif()
        endforeach()
        if(NOT CRAMION_FFMPEG_INCLUDE_DIR OR _cramion_ffmpeg_missing)
            message(FATAL_ERROR "CRAMION_WITH_FFMPEG=ON pero no se encontro FFmpeg 5.1+ "
                                "(faltan: ${_cramion_ffmpeg_missing}). Instala sus paquetes de desarrollo "
                                "(pkg-config) o indica CRAMION_FFMPEG_ROOT con include/ y lib/.")
        endif()
        target_include_directories(CramionCoreObjects PRIVATE "${CRAMION_FFMPEG_INCLUDE_DIR}")
    endif()
    target_link_libraries(CramionCoreObjects PRIVATE ${_cramion_ffmpeg_libs})
    target_link_libraries(CramionCore PRIVATE ${_cramion_ffmpeg_libs})
    # Lo ven todas las fuentes de CramionCore (VideoFiles.cpp acepta rtsp://).
    target_compile_definitions(CramionCoreObjects PRIVATE CRAMION_HAS_FFMPEG=1)
    # Sus bibliotecas junto al editor (la exportacion copia los .dll y .so de
    # la carpeta del editor en cada juego y cramion_package las mete en el
    # zip): las de CRAMION_FFMPEG_ROOT (bin/*.dll en Windows, lib/*.so* en
    # Linux) o, con pkg-config en Windows (MSYS2), las de su prefijo. En
    # Android van junto a libmain.so (CRAMION_FFMPEG_ANDROID_ROOT, CMakeLists raiz).
    set(_cramion_ffmpeg_runtime "")
    set(_cramion_ffmpeg_home "${CRAMION_FFMPEG_ROOT}")
    if(NOT _cramion_ffmpeg_home AND WIN32 AND CRAMION_FFMPEG_FOUND)
        pkg_get_variable(_cramion_ffmpeg_home libavformat prefix)
    endif()
    if(_cramion_ffmpeg_home AND WIN32)
        file(GLOB _cramion_ffmpeg_runtime
             "${_cramion_ffmpeg_home}/bin/avformat-*.dll" "${_cramion_ffmpeg_home}/bin/avcodec-*.dll"
             "${_cramion_ffmpeg_home}/bin/avutil-*.dll" "${_cramion_ffmpeg_home}/bin/swscale-*.dll"
             "${_cramion_ffmpeg_home}/bin/swresample-*.dll" "${_cramion_ffmpeg_home}/bin/avfilter-*.dll"
             "${_cramion_ffmpeg_home}/bin/avdevice-*.dll" "${_cramion_ffmpeg_home}/bin/postproc-*.dll")
    elseif(_cramion_ffmpeg_home AND UNIX AND NOT ANDROID)
        file(GLOB _cramion_ffmpeg_runtime
             "${_cramion_ffmpeg_home}/lib/libavformat.so*" "${_cramion_ffmpeg_home}/lib/libavcodec.so*"
             "${_cramion_ffmpeg_home}/lib/libavutil.so*" "${_cramion_ffmpeg_home}/lib/libswscale.so*"
             "${_cramion_ffmpeg_home}/lib/libswresample.so*")
    endif()
    if(_cramion_ffmpeg_runtime)
        # Su licencia (LGPL/GPL) va con ellas.
        file(GLOB _cramion_ffmpeg_license "${_cramion_ffmpeg_home}/LICENSE*" "${_cramion_ffmpeg_home}/COPYING*")
        set(_cramion_ffmpeg_license_copy "")
        if(_cramion_ffmpeg_license)
            list(GET _cramion_ffmpeg_license 0 _cramion_ffmpeg_license)
            set(_cramion_ffmpeg_license_copy COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${_cramion_ffmpeg_license}" "${CMAKE_BINARY_DIR}/ffmpeg-LICENSE.txt")
        endif()
        add_custom_target(cramion_ffmpeg_runtime
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${_cramion_ffmpeg_runtime} "${CMAKE_BINARY_DIR}"
            ${_cramion_ffmpeg_license_copy}
            COMMENT "FFmpeg: sus bibliotecas junto al editor y al juego")
        add_dependencies(CramionCore cramion_ffmpeg_runtime)
    elseif((WIN32 OR CRAMION_FFMPEG_ROOT) AND NOT ANDROID)
        # (Con pkg-config en Linux son las del sistema: no hace falta copiarlas.)
        message(WARNING "Cramion: no se encontraron las bibliotecas de FFmpeg para copiarlas junto al editor "
                        "(bin/*.dll o lib/*.so en CRAMION_FFMPEG_ROOT): copialas a mano, o el editor y los "
                        "juegos exportados no arrancaran.")
    endif()
    message(STATUS "Cramion: video con FFmpeg (RTSP/RTMP/DASH). Reparte sus bibliotecas con el juego.")
endif()
# Hilos de las conexiones WebSocket (sesion, lector, vigilante).
find_package(Threads REQUIRED)
target_link_libraries(CramionCore PRIVATE Threads::Threads)
# wss:// en Linux: OpenSSL del sistema (libssl-dev). Sin el, ws:// funciona y
# wss:// da un error claro. Windows usa WinHTTP y Android SSLSocket (JNI).
if(UNIX AND NOT APPLE AND NOT ANDROID)
    option(CRAMION_WITH_OPENSSL "wss:// en Linux (OpenSSL del sistema)" ON)
    if(CRAMION_WITH_OPENSSL)
        find_package(OpenSSL 1.1.1 QUIET)
    endif()
    if(CRAMION_WITH_OPENSSL AND OpenSSL_FOUND)
        target_link_libraries(CramionCoreObjects PRIVATE OpenSSL::SSL OpenSSL::Crypto)
        target_link_libraries(CramionCore PRIVATE OpenSSL::SSL OpenSSL::Crypto)
        target_compile_definitions(CramionCoreObjects PRIVATE CRAMION_HAS_OPENSSL=1)
    else()
        message(STATUS "Cramion: sin OpenSSL -> wss:// no disponible en Linux (ws:// si)")
    endif()
endif()

# Android: solo las librerias (el juego); pruebas y herramientas son de PC.
if(ANDROID)
    return()
endif()

# --- Pruebas del ECS (consola) ---
# Compila las fuentes del ECS que no dependen de la implementacion de los
# assets: se puede probar aunque CramionAssets este a medias.
add_executable(CramionCoreTests
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/CoreTests.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/World.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/Components.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/Reflection.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/MathUtil.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/SceneSerializer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/ModelInstantiation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/ComponentPresets.cpp"
    # Components.cpp registra el componente Environment (reflect).
    "${CMAKE_CURRENT_SOURCE_DIR}/src/environment/Environment.cpp"
    # Components.cpp registra KeyframeAnimation (reflect).
    "${CMAKE_CURRENT_SOURCE_DIR}/src/anim/Keyframes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/anim/AnimationLod.cpp"
    # Components.cpp registra Outline (reflect; RM-capas).
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/Outline.cpp"
    # Components.cpp ensena las opciones del pipeline que se usa.
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ecs/RenderPipelineSettings.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/cvar/CVar.cpp"
    # SceneSerializer.cpp suelta el JSON de una escena en otro hilo.
    "${CMAKE_CURRENT_SOURCE_DIR}/src/jobs/JobSystem.cpp"
)
target_include_directories(CramionCoreTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(CramionCoreTests PRIVATE Cramion::FX EnTT::EnTT nlohmann_json::nlohmann_json)
target_compile_options(CramionCoreTests PRIVATE -Wall -Wextra)

# --- Pruebas de la fisica (consola, sin GPU) ---
# Jolt a traves de PhysicsSystem: caidas, eventos, triggers, consultas con
# capas, cinematicos, fuerzas y particulas que chocan.
add_executable(CramionPhysicsTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/PhysicsTests.cpp")
target_link_libraries(CramionPhysicsTests PRIVATE Cramion::Core)
target_compile_options(CramionPhysicsTests PRIVATE -Wall -Wextra)

# --- Pruebas de los sistemas de la 2.1 (consola) ---
add_executable(CramionFeatures21Tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/Features21Tests.cpp")
target_link_libraries(CramionFeatures21Tests PRIVATE Cramion::Core)
target_compile_options(CramionFeatures21Tests PRIVATE -Wall -Wextra)

# --- Pruebas del fuego y el humo simulados (consola, sin GPU) ---
add_executable(CramionFireTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/FireTests.cpp")
target_link_libraries(CramionFireTests PRIVATE Cramion::Core)
target_compile_options(CramionFireTests PRIVATE -Wall -Wextra)

# --- Pruebas de las optimizaciones del roadmap (Insights, particulas, scripting) ---
add_executable(CramionOptimizationTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/OptimizationTests.cpp")
target_link_libraries(CramionOptimizationTests PRIVATE Cramion::Core)
target_compile_options(CramionOptimizationTests PRIVATE -Wall -Wextra)

# --- Pruebas de las cinematicas (consola) ---
add_executable(CramionCinematicsTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/CinematicsTests.cpp")
target_link_libraries(CramionCinematicsTests PRIVATE Cramion::Core)
target_compile_options(CramionCinematicsTests PRIVATE -Wall -Wextra)

# --- Pruebas de la animacion por claves (consola) ---
add_executable(CramionKeyframeTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/KeyframeTests.cpp")
target_link_libraries(CramionKeyframeTests PRIVATE Cramion::Core)
target_compile_options(CramionKeyframeTests PRIVATE -Wall -Wextra)

# --- Pruebas de las capas de render, el viewmodel y los contornos (consola, RM-capas) ---
add_executable(CramionRenderLayersTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/RenderLayersTests.cpp")
target_link_libraries(CramionRenderLayersTests PRIVATE Cramion::Core)
target_compile_options(CramionRenderLayersTests PRIVATE -Wall -Wextra)

# --- Pruebas del terreno (consola) ---
add_executable(CramionTerrainTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/TerrainTests.cpp")
target_link_libraries(CramionTerrainTests PRIVATE Cramion::Core)
target_compile_options(CramionTerrainTests PRIVATE -Wall -Wextra)

# --- Pruebas de los materiales (consola) ---
add_executable(CramionMaterialTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/MaterialTests.cpp")
target_link_libraries(CramionMaterialTests PRIVATE Cramion::Core)
target_compile_options(CramionMaterialTests PRIVATE -Wall -Wextra)
# (shaderc y las plantillas: un .crshader compilado sin renderizador)
cramionfx_deploy(CramionMaterialTests)

# --- Pruebas del VideoPlayer (consola, sin GPU ni codecs) ---
# Decodificador sintetico (cramion://test), AudioSystem Offline y un
# VideoOutput falso. La prueba de Media Foundation se salta si no hay H.264.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/VideoTests.cpp")
    add_executable(CramionVideoTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/VideoTests.cpp")
    target_include_directories(CramionVideoTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(CramionVideoTests PRIVATE Cramion::Core)
    target_compile_options(CramionVideoTests PRIVATE -Wall -Wextra)
endif()

# --- Pruebas del agua (consola) ---
add_executable(CramionWaterTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/WaterTests.cpp")
target_link_libraries(CramionWaterTests PRIVATE Cramion::Core)
target_compile_options(CramionWaterTests PRIVATE -Wall -Wextra)

# --- Pruebas del scripting y del audio (consola) ---
# Multijugador: servidor y clientes en el mismo proceso por 127.0.0.1.
add_executable(CramionNetworkTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/NetworkTests.cpp")
target_link_libraries(CramionNetworkTests PRIVATE Cramion::Core)
target_compile_options(CramionNetworkTests PRIVATE -Wall -Wextra)

# HTTP: un servidor local con winsock (solo Windows).
if(WIN32)
    add_executable(CramionHttpTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/HttpTests.cpp")
    target_link_libraries(CramionHttpTests PRIVATE Cramion::Core ws2_32)
    target_compile_options(CramionHttpTests PRIVATE -Wall -Wextra)
endif()

# WebSocket: el protocolo sin red (tramas, saludo, base64, SHA-1, UTF-8) y las
# conexiones contra un servidor local (tests/WsTestServer.h). Tambien en Linux.
add_executable(CramionWsProtocolTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/WsProtocolTests.cpp")
target_include_directories(CramionWsProtocolTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionWsProtocolTests PRIVATE Cramion::Core)
target_compile_options(CramionWsProtocolTests PRIVATE -Wall -Wextra)
add_executable(CramionWebSocketTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/WebSocketTests.cpp")
target_include_directories(CramionWebSocketTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(CramionWebSocketTests PRIVATE Cramion::Core $<$<PLATFORM_ID:Windows>:ws2_32> $<$<PLATFORM_ID:Windows>:bcrypt>)
target_compile_options(CramionWebSocketTests PRIVATE -Wall -Wextra)

add_executable(CramionScriptingTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/ScriptingTests.cpp")
target_link_libraries(CramionScriptingTests PRIVATE Cramion::Core)
target_compile_options(CramionScriptingTests PRIVATE -Wall -Wextra)

# --- Pruebas de la entrada por acciones (Enhanced Input) y su API ---
add_executable(CramionInputTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/InputTests.cpp")
target_link_libraries(CramionInputTests PRIVATE Cramion::Core)
target_compile_options(CramionInputTests PRIVATE -Wall -Wextra)

# --- Pruebas de la interfaz del juego (consola) ---
add_executable(CramionUiTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/UiTests.cpp")
target_link_libraries(CramionUiTests PRIVATE Cramion::Core)

# --- Pruebas de los vehiculos (consola) ---
add_executable(CramionPackTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/PackTests.cpp")
target_link_libraries(CramionPackTests PRIVATE Cramion::Core)
# src/: asset/CrData.h (los .crdata danados, ROADMAP 3.6).
target_include_directories(CramionPackTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_executable(CramionVehicleTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/VehicleTests.cpp")
target_link_libraries(CramionVehicleTests PRIVATE Cramion::Core)

# --- Pruebas de la navegacion (consola) ---
# Recast/Detour: malla dentro del volumen, caminos que rodean obstaculos,
# regeneracion al mover un collider, modificadores y agentes que llegan.
add_executable(CramionNavigationTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/NavigationTests.cpp")
target_link_libraries(CramionNavigationTests PRIVATE Cramion::Core)
target_compile_options(CramionNavigationTests PRIVATE -Wall -Wextra)

# --- Pruebas de los shaders de superficie del usuario (consola; shaderc) ---
add_executable(CramionShaderTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/ShaderTests.cpp")
target_link_libraries(CramionShaderTests PRIVATE Cramion::Core)
target_compile_options(CramionShaderTests PRIVATE -Wall -Wextra)
cramionfx_deploy(CramionShaderTests)

# --- Pruebas de la salida de imagen (consola, sin GPU): LUT .cube, formato HDR, baja latencia ---
add_executable(CramionOutputTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/OutputTests.cpp")
target_link_libraries(CramionOutputTests PRIVATE Cramion::Core)
target_compile_options(CramionOutputTests PRIVATE -Wall -Wextra)

# --- Pruebas del cambio de pipeline (realista / PSX) y sus mandos (consola, sin GPU) ---
add_executable(CramionRenderPipelineTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/RenderPipelineTests.cpp")
target_link_libraries(CramionRenderPipelineTests PRIVATE Cramion::Core)
target_compile_options(CramionRenderPipelineTests PRIVATE -Wall -Wextra)
# Lee los fuentes de los shaders (las constantes que repiten).
target_compile_definitions(CramionRenderPipelineTests PRIVATE
    CRAMION_SHADER_DIR="${CMAKE_SOURCE_DIR}/CramionFX/shaders")

# --- Pruebas de las sondas de reflexion colocadas y el empaquetado de la luz (consola, sin GPU) ---
add_executable(CramionReflectionProbeTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/ReflectionProbeTests.cpp")
target_link_libraries(CramionReflectionProbeTests PRIVATE Cramion::Core)
target_compile_options(CramionReflectionProbeTests PRIVATE -Wall -Wextra)
# Lee los fuentes de los shaders (GpuLights tal como lo declaran).
target_compile_definitions(CramionReflectionProbeTests PRIVATE
    CRAMION_SHADER_DIR="${CMAKE_SOURCE_DIR}/CramionFX/shaders")

# --- Pruebas de la animacion (consola) ---
add_executable(CramionAnimationTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/AnimationTests.cpp")
target_link_libraries(CramionAnimationTests PRIVATE Cramion::Core)
target_compile_options(CramionAnimationTests PRIVATE -Wall -Wextra)

# --- Pruebas de las maquinas de estados de IA (consola) ---
add_executable(CramionStateMachineTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/StateMachineTests.cpp")
target_link_libraries(CramionStateMachineTests PRIVATE Cramion::Core)
target_compile_options(CramionStateMachineTests PRIVATE -Wall -Wextra)

# --- Pruebas de la API de scripting en C++ (consola) ---
add_executable(CramionNativeApiTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/NativeApiTests.cpp")
target_link_libraries(CramionNativeApiTests PRIVATE Cramion::Core)
target_compile_options(CramionNativeApiTests PRIVATE -Wall -Wextra)

# --- Pruebas de cada modulo de la API de scripting (tests/native, consola) ---
# Una por modulo (src/scripting/native): <Modulo>Tests.cpp -> CramionApi<Modulo>Tests.
file(GLOB CRAMION_API_TESTS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/native/*Tests.cpp")
foreach(test_source IN LISTS CRAMION_API_TESTS)
    get_filename_component(test_name "${test_source}" NAME_WE)
    add_executable(CramionApi${test_name} "${test_source}")
    # tests/: cabeceras comunes de las pruebas (WsTestServer.h).
    target_include_directories(CramionApi${test_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
    target_link_libraries(CramionApi${test_name} PRIVATE Cramion::Core $<$<PLATFORM_ID:Windows>:ws2_32>)
    target_compile_options(CramionApi${test_name} PRIVATE -Wall -Wextra)
endforeach()

# --- Pruebas de los prefabs (consola) ---
add_executable(CramionPrefabTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/PrefabTests.cpp")
target_link_libraries(CramionPrefabTests PRIVATE Cramion::Core)
target_compile_options(CramionPrefabTests PRIVATE -Wall -Wextra)

# --- Pruebas del World Partition (consola) ---
add_executable(CramionWorldPartitionTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/WorldPartitionTests.cpp")
target_link_libraries(CramionWorldPartitionTests PRIVATE Cramion::Core)
target_compile_options(CramionWorldPartitionTests PRIVATE -Wall -Wextra)

# --- Pruebas del cambio de escena (consola): nada de la escena anterior se
# queda (teselas, celdas, colliders, navegacion) y el origen flotante ---
add_executable(CramionSceneChangeTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/SceneChangeTests.cpp")
target_link_libraries(CramionSceneChangeTests PRIVATE Cramion::Core)
target_compile_options(CramionSceneChangeTests PRIVATE -Wall -Wextra)

# --- Pruebas de Scene.loadAsync (consola, sin GPU): carga en segundo plano,
# progreso, allowActivation, Single/Additive, DontDestroyOnLoad ---
add_executable(CramionSceneLoadTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/SceneLoadTests.cpp")
target_link_libraries(CramionSceneLoadTests PRIVATE Cramion::Core)
target_compile_options(CramionSceneLoadTests PRIVATE -Wall -Wextra)

# --- Pruebas de las mallas creadas por codigo (consola) ---
add_executable(CramionMeshTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/MeshTests.cpp")
target_link_libraries(CramionMeshTests PRIVATE Cramion::Core)
target_compile_options(CramionMeshTests PRIVATE -Wall -Wextra)

# --- Pruebas de la geometria virtualizada (consola): la jerarquia de clusteres,
# sus cortes sin grietas, el error y la cache ---
add_executable(CramionClusterTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/ClusterTests.cpp")
target_link_libraries(CramionClusterTests PRIVATE Cramion::Core)
target_compile_options(CramionClusterTests PRIVATE -Wall -Wextra)

# --- Pruebas del cargador de FBX con ufbx y de las formas de mezcla (consola).
# Con carpetas como argumentos, paridad assimp/ufbx de sus .fbx ---
add_executable(CramionFbxTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/FbxTests.cpp")
target_link_libraries(CramionFbxTests PRIVATE Cramion::Core)
target_compile_options(CramionFbxTests PRIVATE -Wall -Wextra)

# --- Pruebas del modelado poligonal (mallas editables, consola) ---
add_executable(CramionModelingTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/ModelingTests.cpp")
target_link_libraries(CramionModelingTests PRIVATE Cramion::Core)
target_compile_options(CramionModelingTests PRIVATE -Wall -Wextra)

# --- Pruebas de las CVars y de los scripts de C++ aislados (consola) ---
# Compila scripts que fallan a proposito y los ejecuta en CramionScriptHost.
add_executable(CramionCppScriptTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/CppScriptTests.cpp")
target_link_libraries(CramionCppScriptTests PRIVATE Cramion::Core)
target_compile_options(CramionCppScriptTests PRIVATE -Wall -Wextra)
target_compile_definitions(CramionCppScriptTests PRIVATE
    CRAMION_SDK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/sdk" CRAMION_BIN_DIR="${CMAKE_BINARY_DIR}")

# --- Pruebas de las corrutinas y los invoke de los scripts de C++ (consola, sin
# motor ni proceso de scripts: el SDK compilado aqui, con frames simulados) ---
add_executable(CramionCoroutineTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/CoroutineTests.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/sdk/cramion/ScriptMain.cpp")
target_include_directories(CramionCoroutineTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/sdk")
target_compile_options(CramionCoroutineTests PRIVATE -Wall -Wextra)

# --- Pruebas del mundo de bloques (consola) ---
add_executable(CramionVoxelTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/VoxelTests.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/VoxelDimensionTests.cpp")
target_link_libraries(CramionVoxelTests PRIVATE Cramion::Core)
target_compile_options(CramionVoxelTests PRIVATE -Wall -Wextra)

# Demo MiniGolf (kit de Kenney): crea el proyecto con sus escenas y lo prueba
# sin ventana (cramion_minigolf <kit> tools/minigolf <destino> --probar).
add_executable(cramion_minigolf "${CMAKE_CURRENT_SOURCE_DIR}/tools/MiniGolfDemo.cpp")
target_link_libraries(cramion_minigolf PRIVATE Cramion::Core)
target_compile_definitions(cramion_minigolf PRIVATE
    CRAMION_SDK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/sdk" CRAMION_BIN_DIR="${CMAKE_BINARY_DIR}")

# Referencia de componentes del manual (docs-src/pages/componentes-*.html),
# generada desde la reflexion: cramion_docgen <carpeta docs-src/pages>.
# La API para los scripts de C++ (sdk/cramion/Api.gen.h), generada desde el
# registro de la API (ScriptSystem::apiRegistry). No se regenera al compilar:
# se ejecuta a mano (cramion_sdkgen sdk/cramion) cuando cambia el registro.
add_executable(cramion_sdkgen "${CMAKE_CURRENT_SOURCE_DIR}/tools/SdkGen.cpp")
target_link_libraries(cramion_sdkgen PRIVATE Cramion::Core)

# Vista previa de las dimensiones del mundo de bloques: una zona a OBJ con
# color por vertice (cramion_dimension_preview <dimension> <salida.obj>).
add_executable(cramion_dimension_preview "${CMAKE_CURRENT_SOURCE_DIR}/tools/DimensionPreview.cpp")
target_link_libraries(cramion_dimension_preview PRIVATE Cramion::Core)

add_executable(cramion_docgen "${CMAKE_CURRENT_SOURCE_DIR}/tools/DocGen.cpp")
target_link_libraries(cramion_docgen PRIVATE Cramion::Core)

# Herramienta: tiempo de carga y conversion de clips (.cranim)
add_executable(cramion_cliptime "${CMAKE_CURRENT_SOURCE_DIR}/tests/ClipTimingTool.cpp")
target_link_libraries(cramion_cliptime PRIVATE Cramion::Core)

# Herramienta: el render en estereo de VR sin casco (ventana invisible, capas
# de validacion si estan). Junto al editor: usa su carpeta shaders/.
add_executable(cramion_stereo_check "${CMAKE_CURRENT_SOURCE_DIR}/tools/StereoRenderCheck.cpp")
target_link_libraries(cramion_stereo_check PRIVATE Cramion::Core)
set_target_properties(cramion_stereo_check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# Prueba de la compresion de texturas (BC1/BC7 por uso, claves portables del
# juego exportado): solo CramionFX, sin GPU.
add_executable(CramionTextureTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/TextureCompressionTests.cpp")
target_link_libraries(CramionTextureTests PRIVATE Cramion::FX)

# Pruebas de Android (sin GPU ni red): texturas de movil ASTC/ETC2 (solo
# CramionFX) y RAM de los modelos + informes de cierre (CramionCore).
add_executable(CramionMobileTextureTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/MobileTextureTests.cpp")
target_link_libraries(CramionMobileTextureTests PRIVATE Cramion::FX)
target_compile_options(CramionMobileTextureTests PRIVATE -Wall -Wextra)
add_executable(CramionRamCrashTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/RamCrashTests.cpp")
target_link_libraries(CramionRamCrashTests PRIVATE Cramion::Core)
target_compile_options(CramionRamCrashTests PRIVATE -Wall -Wextra)
# Cramion 3.0 (v3-transparentes): orden entre familias de transparentes y
# datos de la niebla de lo transparente (consola, sin GPU).
add_executable(CramionTransparentTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/TransparentTests.cpp")
target_link_libraries(CramionTransparentTests PRIVATE Cramion::FX)
target_compile_options(CramionTransparentTests PRIVATE -Wall -Wextra)

# Tanda 3.0 (v3-assets): grafo de dependencias de los assets, exportar solo
# lo usado, borrado seguro y cambios con el editor cerrado (sin GPU).
add_executable(CramionAssetGraphTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/AssetGraphTests.cpp")
target_link_libraries(CramionAssetGraphTests PRIVATE Cramion::Core)
target_include_directories(CramionAssetGraphTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")  # asset/CrData.h
target_compile_options(CramionAssetGraphTests PRIVATE -Wall -Wextra)

# v31-hilos: lo que el frame reparte entre los hilos da lo mismo que en serie
# (fisica, core::parallelFor de FX, lotes fuera de la vista).
add_executable(CramionHilosTests "${CMAKE_CURRENT_SOURCE_DIR}/tests/HilosTests.cpp")
target_link_libraries(CramionHilosTests PRIVATE Cramion::Core)
target_compile_options(CramionHilosTests PRIVATE -Wall -Wextra)

# Herramienta: banco de pruebas del render (ventana invisible): tiempos de GPU
# por pasada y ruido temporal con la camara quieta (el "hormigueo" del
# trazado de rayos). En su propia carpeta (bench/) con sus shaders: compilarla
# sola no toca los del editor.
add_executable(cramion_render_bench "${CMAKE_CURRENT_SOURCE_DIR}/tools/RenderBench.cpp")
target_link_libraries(cramion_render_bench PRIVATE Cramion::FX)
set_target_properties(cramion_render_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bench")
cramionfx_deploy(cramion_render_bench)

# Herramienta: banco de la geometria virtualizada (VirtualGeometry.h): muchas
# copias de una roca de millones de triangulos, con y sin jerarquia de clusteres,
# contra la malla completa; saltos de detalle con la camara en marcha (--flight) y
# huecos (--holes). Junto al otro banco (los mismos shaders).
add_executable(cramion_virtual_bench "${CMAKE_CURRENT_SOURCE_DIR}/tools/VirtualGeometryBench.cpp")
target_link_libraries(cramion_virtual_bench PRIVATE Cramion::FX)
set_target_properties(cramion_virtual_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bench")
cramionfx_deploy(cramion_virtual_bench)

# Herramienta: banco de los niveles de detalle (generateLods), sin GPU: lee modelos
# .crdata y compara el error que declara cada nivel con el que tiene de verdad.
add_executable(cramion_lod_bench "${CMAKE_CURRENT_SOURCE_DIR}/tools/LodBench.cpp")
target_link_libraries(cramion_lod_bench PRIVATE Cramion::Core)
set_target_properties(cramion_lod_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bench")

# Herramienta: banco del World Partition, sin GPU, con una escena de verdad: lo que
# tarda en empezar y lo que cuesta cada frame, y si esta cargado lo que toca.
add_executable(cramion_partition_bench "${CMAKE_CURRENT_SOURCE_DIR}/tools/PartitionBench.cpp")
target_link_libraries(cramion_partition_bench PRIVATE Cramion::Core)
set_target_properties(cramion_partition_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bench")

# Herramienta: banco de pruebas del streaming por prefabs (ventana invisible):
# instancia, activa/desactiva y destruye celdas de un proyecto (por defecto las
# de Ashbound de Overthrow_Arena) con el bucle de frames de verdad (RenderSync
# + drawFrame) y mide max/p99 del frame, el reparto y la memoria (fugas).
# En su propia carpeta (streambench/) con sus shaders.
add_executable(cramion_stream_bench "${CMAKE_CURRENT_SOURCE_DIR}/tools/StreamingBench.cpp")
target_link_libraries(cramion_stream_bench PRIVATE Cramion::Core $<$<PLATFORM_ID:Windows>:psapi>)
set_target_properties(cramion_stream_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/streambench")
cramionfx_deploy(cramion_stream_bench)

# Herramienta (3.1): medidas de la compilacion de los scripts de C++ (CppBuild.h):
# frio, sin cambios, un .cpp y una cabecera por nivel -O, y la de antes (un
# proceso). Junto a toolchain/ (el compilador incluido).
add_executable(cramion_cppbuild_bench "${CMAKE_CURRENT_SOURCE_DIR}/tools/CppBuildBench.cpp")
target_link_libraries(cramion_cppbuild_bench PRIVATE Cramion::Core)
set_target_properties(cramion_cppbuild_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# --- Fuzzing (CRAMION_FUZZ, cmake/CramionSanitize.cmake): objetivos de libFuzzer
# para los formatos que llegan de fuera (ver PRUEBAS.md) ---
if(CRAMION_FUZZ)
    add_subdirectory(fuzz)
endif()
