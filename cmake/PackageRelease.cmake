# Empaqueta el motor compilado en un zip listo para descargar:
#
#   Cramion-<version>-win64/
#     CramionEditor.exe, CramionPlayer.exe, cramion.exe, CramionMcp.exe (puente MCP),
#     CramionUpdater.exe (actualizador), crwpack.exe (paquetes .crwpack de la Cramion Store)
#     shaders/ (con source/ de los .crshader), editor_icons/, player_banner.png
#     android/ (libmain.so y libcramion_scripthost.so por ABI: Exportar a Android)
#     shaderc_shared.dll                  (compila los shaders propios)
#     msvcp140.dll, vcruntime140*.dll   (runtime de C++, si se encuentra)
#     LICENSE, TRADEMARK.md, THIRD_PARTY_NOTICES.md, README.md, CHANGELOG.md, LEEME.txt, docs/ (web y referencia de scripting)
#
# Lo llama el target cramion_package:
#   cmake -DBIN_DIR=... -DSOURCE_DIR=... -DVERSION=... -P PackageRelease.cmake
#
# Al lado, Cramion-win64.zip.sha256 (subelo tambien a la release: el
# actualizador comprueba el zip con el antes de instalar) y, con
# -DCRAMION_SIGN_KEY=<clave.key> o la variable de entorno CRAMION_SIGN_KEY,
# Cramion-win64.zip.sig: su firma Ed25519 (ver cmake/FirmaRelease.cmake).
#
# El zip queda en <BIN_DIR>/Cramion-win64.zip: nombre sin version para que el
# enlace de descarga de la web (releases/latest/download/...) no cambie.
#
# Simbolos (Release con CRAMION_RELEASE_PDB): los .pdb de los mismos .exe NO
# van en el zip del motor; se archivan por version en
# <BIN_DIR>/symbols/<version>/ y en <BIN_DIR>/symbols/Cramion-<version>-win64-symbols.zip
# (guardalo con la release: con el, los minidumps de esa version dan funcion
# y linea en WinDbg o Visual Studio). Las versiones anteriores no se borran.
# Las escenas de demostracion no se incluyen: pesan mucho y sus licencias no
# permiten redistribuirlas.

foreach(var BIN_DIR SOURCE_DIR VERSION)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "PackageRelease.cmake: falta -D${var}=")
    endif()
endforeach()

set(name "Cramion-${VERSION}-win64")
set(stage "${BIN_DIR}/package/${name}")
set(zip "${BIN_DIR}/Cramion-win64.zip")

file(REMOVE_RECURSE "${BIN_DIR}/package")
file(MAKE_DIRECTORY "${stage}")

foreach(exe CramionEditor.exe CramionPlayer.exe cramion.exe CramionMcp.exe CramionUpdater.exe CramionScriptHost.exe crwpack.exe)
    if(NOT EXISTS "${BIN_DIR}/${exe}")
        message(FATAL_ERROR "Falta ${BIN_DIR}/${exe}: compila antes el proyecto.")
    endif()
    file(COPY "${BIN_DIR}/${exe}" DESTINATION "${stage}")
endforeach()
file(COPY "${BIN_DIR}/shaders" "${BIN_DIR}/editor_icons" "${BIN_DIR}/player_banner.png" DESTINATION "${stage}")
# Biblioteca de fotos del suelo (generador de terreno).
if(EXISTS "${BIN_DIR}/suelos/FUENTES.txt")
    file(COPY "${BIN_DIR}/suelos" DESTINATION "${stage}")
else()
    message(WARNING "Falta suelos/ (fotos del suelo): el generador de terreno usara sus texturas generadas.")
endif()
# Plantillas del Hub: sus scripts, modelos, texturas y sonidos.
if(EXISTS "${BIN_DIR}/plantillas")
    file(COPY "${BIN_DIR}/plantillas" DESTINATION "${stage}")
else()
    message(WARNING "Falta plantillas/: el Hub solo podra crear proyectos vacios.")
endif()
# Scripts de C++: el SDK y el compilador incluido (clang/clangd de llvm-mingw).
file(COPY "${BIN_DIR}/sdk" DESTINATION "${stage}")
if(EXISTS "${BIN_DIR}/toolchain/bin/clang++.exe")
    file(COPY "${BIN_DIR}/toolchain" DESTINATION "${stage}" PATTERN ".cramion-*" EXCLUDE)
else()
    message(WARNING "Falta toolchain/ (llvm-mingw): los scripts de C++ necesitaran clang o Visual Studio instalados.")
endif()
# Runtime de Android (exportar APK/AAB), si se compilo con el NDK.
if(EXISTS "${BIN_DIR}/android/arm64-v8a/libmain.so")
    # Sin bundletool.jar (32 MB): el editor lo descarga el primer AAB.
    file(COPY "${BIN_DIR}/android" DESTINATION "${stage}" PATTERN "*.jar" EXCLUDE)
else()
    message(WARNING "Falta android/arm64-v8a/libmain.so: el paquete no podra exportar a Android.")
endif()
# Compilador de los shaders de superficie del usuario (.crshader).
if(EXISTS "${BIN_DIR}/shaderc_shared.dll")
    file(COPY "${BIN_DIR}/shaderc_shared.dll" DESTINATION "${stage}")
else()
    message(WARNING "Falta shaderc_shared.dll: los shaders propios no compilaran en el paquete.")
endif()
# Escaladores de los fabricantes (se cargan al elegirlos; sin ellos, TAA) y
# sus licencias: AMD FSR 3.1 (MIT) y el runtime de NVIDIA DLSS (redistribuible
# con la aplicacion segun la licencia del SDK).
foreach(dll amd_fidelityfx_vk.dll nvngx_dlss.dll nvngx_dlssd.dll)
    if(EXISTS "${BIN_DIR}/${dll}")
        file(COPY "${BIN_DIR}/${dll}" DESTINATION "${stage}")
    else()
        message(WARNING "Falta ${dll}: ese escalador no estara disponible en el paquete.")
    endif()
endforeach()
# Video con FFmpeg (CRAMION_WITH_FFMPEG): sus DLL las copia la compilacion
# junto al editor (y el editor, en cada juego exportado).
file(GLOB ffmpeg_dlls "${BIN_DIR}/avformat-*.dll" "${BIN_DIR}/avcodec-*.dll" "${BIN_DIR}/avutil-*.dll"
                      "${BIN_DIR}/swscale-*.dll" "${BIN_DIR}/swresample-*.dll" "${BIN_DIR}/avfilter-*.dll"
                      "${BIN_DIR}/avdevice-*.dll" "${BIN_DIR}/postproc-*.dll")
if(ffmpeg_dlls)
    file(COPY ${ffmpeg_dlls} DESTINATION "${stage}")
endif()
file(MAKE_DIRECTORY "${stage}/licencias")
if(ffmpeg_dlls AND EXISTS "${BIN_DIR}/ffmpeg-LICENSE.txt")
    file(COPY_FILE "${BIN_DIR}/ffmpeg-LICENSE.txt" "${stage}/licencias/FFmpeg-LICENSE.txt")
endif()
if(EXISTS "${BIN_DIR}/_deps/fidelityfx/LICENSE.txt")
    file(COPY_FILE "${BIN_DIR}/_deps/fidelityfx/LICENSE.txt" "${stage}/licencias/AMD-FidelityFX-LICENSE.txt")
endif()
if(EXISTS "${BIN_DIR}/toolchain/LICENSE.TXT")
    file(COPY_FILE "${BIN_DIR}/toolchain/LICENSE.TXT" "${stage}/licencias/llvm-mingw-LICENSE.txt")
endif()
if(EXISTS "${BIN_DIR}/_deps/dlss/LICENSE.txt")
    file(COPY_FILE "${BIN_DIR}/_deps/dlss/LICENSE.txt" "${stage}/licencias/NVIDIA-DLSS-LICENSE.txt")
endif()
file(COPY "${SOURCE_DIR}/LICENSE" "${SOURCE_DIR}/TRADEMARK.md" "${SOURCE_DIR}/THIRD_PARTY_NOTICES.md" "${SOURCE_DIR}/README.md" DESTINATION "${stage}")
if(EXISTS "${SOURCE_DIR}/CHANGELOG.md")
    file(COPY "${SOURCE_DIR}/CHANGELOG.md" DESTINATION "${stage}")
endif()
# La documentacion viaja con el motor (se abre sin conexion salvo el estilo).
# Solo lo que la web necesita (html, manual, imagenes, la Store): sin el video de fondo,
# el docs.zip para subirla ni restos que acaben en la carpeta (una copia de
# 16 MB de docs.zip con otro nombre llego a colarse en el zip).
file(MAKE_DIRECTORY "${stage}/docs")
file(GLOB docs_pages "${SOURCE_DIR}/docs/*.html" "${SOURCE_DIR}/docs/.nojekyll")
file(COPY ${docs_pages} DESTINATION "${stage}/docs")
foreach(folder manual img medios letra store)
    if(EXISTS "${SOURCE_DIR}/docs/${folder}")
        file(COPY "${SOURCE_DIR}/docs/${folder}" DESTINATION "${stage}/docs" PATTERN "*.mp4" EXCLUDE)
    endif()
endforeach()

# Runtime de Visual C++ junto a los .exe (despliegue local, permitido por la
# licencia del redistribuible). El editor copia los .dll de su carpeta en cada
# juego exportado, asi que tambien los llevan los juegos.
file(GLOB crt_dirs
    "$ENV{ProgramFiles}/Microsoft Visual Studio/*/*/VC/Redist/MSVC/*/x64/Microsoft.VC14*.CRT"
    "$ENV{ProgramFiles\(x86\)}/Microsoft Visual Studio/*/*/VC/Redist/MSVC/*/x64/Microsoft.VC14*.CRT")
list(SORT crt_dirs COMPARE NATURAL ORDER DESCENDING)
set(crt_found FALSE)
foreach(dir IN LISTS crt_dirs)
    if(EXISTS "${dir}/msvcp140.dll" AND EXISTS "${dir}/vcruntime140.dll" AND EXISTS "${dir}/vcruntime140_1.dll")
        file(COPY "${dir}/msvcp140.dll" "${dir}/vcruntime140.dll" "${dir}/vcruntime140_1.dll" DESTINATION "${stage}")
        message(STATUS "Runtime de C++: ${dir}")
        set(crt_found TRUE)
        break()
    endif()
endforeach()
if(NOT crt_found)
    message(WARNING "No se encontro el redistribuible de Visual C++: el zip necesitara que el usuario lo instale.")
endif()

file(WRITE "${stage}/LEEME.txt"
"Cramion ${VERSION} para Windows x64
=====================================

CramionEditor.exe   Editor de escenas: crea un proyecto, edita y pulsa Play.
CramionPlayer.exe   Ejecutable de los juegos exportados (Archivo > Exportar juego).
CramionUpdater.exe  Actualizador: busca, descarga e instala la version nueva
                    (el editor avisa solo y guarda todo antes).
cramion.exe         Demo de render. Necesita las escenas de demostracion en
                    assets/ (no incluidas; ver README.md).
crwpack.exe         Paquetes .crwpack de la Cramion Store desde la consola:
                    crwpack pack|unpack|list|info|verify (crwpack sin
                    argumentos muestra la ayuda). En el editor: Ventana >
                    Package Manager y Archivo > Exportar carpeta como paquete.

Requisitos
----------
- Windows 10/11 x64.
- GPU y controlador con Vulkan 1.3 (el controlador instala vulkan-1.dll).
- Si falta MSVCP140.dll o VCRUNTIME140.dll, instala el redistribuible de
  Visual C++ x64: https://aka.ms/vs/17/release/vc_redist.x64.exe

No separes los .exe de las carpetas shaders/, editor_icons/, suelos/ y plantillas/.

Documentacion: docs/manual/index.html (como programar en C++: API completa y
ejemplos) y docs/index.html. Para empezar, crea un proyecto desde el Hub con
una plantilla (primera persona, tercera persona o el valle del rio) y dale a
Play.

Licencia
--------
Gratis para hacer juegos y venderlos, sin regalias. No se permite vender,
revender ni resubir el motor o el editor (ver LICENSE y TRADEMARK.md).
La unica descarga oficial es https://cramion.mantraxstudios.com
El codigo fuente se entrega solo con licencia de codigo fuente:
tupapienrakion1234@gmail.com
Librerias de terceros: THIRD_PARTY_NOTICES.md y la carpeta licencias/.
")

file(REMOVE "${zip}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E tar cf "${zip}" --format=zip "${name}"
    WORKING_DIRECTORY "${BIN_DIR}/package"
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "No se pudo crear ${zip}")
endif()
# SHA-256 del zip: se sube a la release junto a el (Cramion-win64.zip.sha256)
# y el actualizador lo comprueba antes de instalar.
file(SHA256 "${zip}" zip_hash)
file(WRITE "${zip}.sha256" "${zip_hash}  Cramion-win64.zip\n")
message(STATUS "SHA-256: ${zip_hash}")
# Firma Ed25519 (Cramion-win64.zip.sig) con CRAMION_SIGN_KEY.
include("${CMAKE_CURRENT_LIST_DIR}/FirmaRelease.cmake")
cramion_sign_release("${zip}")
file(SIZE "${zip}" size)
math(EXPR size_mb "${size} / 1048576")
message(STATUS "Paquete listo: ${zip} (${size_mb} MB)")

# --- Simbolos de esta version (aparte del paquete) ---
# Cada .pdb tiene que ser del mismo enlazado que su .exe (el GUID del .exe
# apunta a el): uno mas viejo que su .exe no sirve y se avisa.
set(symbols_root "${BIN_DIR}/symbols")
set(symbols_name "Cramion-${VERSION}-win64-symbols")
set(symbols_stage "${symbols_root}/${VERSION}")
set(symbols_zip "${symbols_root}/${symbols_name}.zip")
file(REMOVE_RECURSE "${symbols_stage}")
file(MAKE_DIRECTORY "${symbols_stage}")
set(symbols_count 0)
set(symbols_list "")
foreach(exe CramionEditor.exe CramionPlayer.exe cramion.exe CramionMcp.exe CramionUpdater.exe CramionScriptHost.exe crwpack.exe CramionServer.exe)
    get_filename_component(stem "${exe}" NAME_WE)
    set(pdb "${BIN_DIR}/${stem}.pdb")
    if(NOT EXISTS "${BIN_DIR}/${exe}" OR NOT EXISTS "${pdb}")
        continue()
    endif()
    # Un minuto de margen: el enlazador escribe los dos casi a la vez.
    file(TIMESTAMP "${BIN_DIR}/${exe}" exe_time "%s" UTC)
    file(TIMESTAMP "${pdb}" pdb_time "%s" UTC)
    math(EXPR pdb_age "${exe_time} - ${pdb_time}")
    if(pdb_age GREATER 60)
        message(WARNING "${stem}.pdb es mas viejo que ${exe}: no se archiva (vuelve a compilar)")
        continue()
    endif()
    file(COPY "${pdb}" DESTINATION "${symbols_stage}")
    file(SHA256 "${BIN_DIR}/${exe}" exe_hash)
    string(APPEND symbols_list "${exe}  ${exe_hash}\n")
    math(EXPR symbols_count "${symbols_count} + 1")
endforeach()
if(symbols_count EQUAL 0)
    file(REMOVE_RECURSE "${symbols_stage}")
    message(WARNING "No hay .pdb junto a los .exe: el paquete sale sin simbolos "
                    "(Release con -DCRAMION_RELEASE_PDB=ON los genera).")
else()
    # Que .exe corresponde a estos simbolos (por si se mezclan versiones).
    file(WRITE "${symbols_stage}/SIMBOLOS.txt"
"Simbolos de Cramion ${VERSION} (win64). Solo valen para estos ejecutables (SHA-256):

${symbols_list}
WinDbg / Visual Studio: anade esta carpeta a la ruta de simbolos y abre el
minidump (.dmp) de %LOCALAPPDATA%/Cramion/Crashes.
")
    file(REMOVE "${symbols_zip}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar cf "${symbols_zip}" --format=zip "${VERSION}"
        WORKING_DIRECTORY "${symbols_root}"
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "No se pudo crear ${symbols_zip}")
    endif()
    file(SIZE "${symbols_zip}" size)
    math(EXPR size_mb "${size} / 1048576")
    message(STATUS "Simbolos: ${symbols_zip} (${symbols_count} .pdb, ${size_mb} MB)")
endif()
