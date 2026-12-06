# Firma Ed25519 del paquete de una release (ROADMAP 3.5). La incluyen
# PackageRelease.cmake y PackageReleaseLinux.cmake.
#
#   cramion_sign_release(<archivo>)
#
# Con -DCRAMION_SIGN_KEY=<clave.key> (o la variable de entorno
# CRAMION_SIGN_KEY), crfirma deja al lado <archivo>.sig: la firma de los bytes
# del paquete. Subela a la release junto al zip y su .sha256. El actualizador
# la comprueba con la clave publica que trae (CramionUpdater/src/Signature.cpp)
# y no instala un zip con una firma que no vale.
#
# La clave privada NUNCA va en el repositorio ni en el zip: se guarda aparte
# (por ejemplo D:/Trabajo/NewProyects/claves/cramion-release-ed25519.key).
# Sin clave, el paquete sale sin firma (el actualizador lo acepta con el
# SHA-256 y avisa) y se borra una .sig vieja para no subirla con un zip nuevo.

function(cramion_sign_release file)
    set(key "${CRAMION_SIGN_KEY}")
    if(NOT key AND DEFINED ENV{CRAMION_SIGN_KEY})
        set(key "$ENV{CRAMION_SIGN_KEY}")
    endif()
    file(REMOVE "${file}.sig")
    if(NOT key)
        message(STATUS "Sin CRAMION_SIGN_KEY: el paquete sale sin firma Ed25519 (el actualizador lo acepta con el SHA-256)")
        return()
    endif()
    if(NOT EXISTS "${key}")
        message(FATAL_ERROR "CRAMION_SIGN_KEY: no existe ${key}")
    endif()
    if(NOT CRFIRMA OR NOT EXISTS "${CRFIRMA}")
        message(FATAL_ERROR "Para firmar hace falta crfirma (objetivo crfirma); no esta en '${CRFIRMA}'")
    endif()
    execute_process(COMMAND "${CRFIRMA}" firmar "${key}" "${file}" RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        file(REMOVE "${file}.sig")
        message(FATAL_ERROR "No se pudo firmar ${file}")
    endif()
    # Tiene que valer con las claves publicas del actualizador de este build:
    # una release con una firma que no valga no se podria instalar.
    execute_process(COMMAND "${CRFIRMA}" verificar "${file}" RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        file(REMOVE "${file}.sig")
        message(FATAL_ERROR "La firma de ${file} no vale con la clave publica del actualizador "
                            "(CramionUpdater/src/Signature.cpp, kReleaseKeys). Es la clave de las releases?")
    endif()
    message(STATUS "Firma Ed25519: ${file}.sig (subela a la release junto al paquete)")
endfunction()
