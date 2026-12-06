#!/usr/bin/env bash
# Comprueba que lo generado que esta en el repositorio es lo que sale de sus
# fuentes. Lo usa .github/workflows/ci.yml y se pasa igual en local (PRUEBAS.md)
# con cualquier carpeta de compilacion que tenga las herramientas:
#
#   bash .github/scripts/comprobar-generados.sh sdk    <build>
#       CramionCore/sdk/cramion (Api.gen.h...) = cramion_sdkgen
#   bash .github/scripts/comprobar-generados.sh docs   <build>
#       docs-src con el codigo: pages/componentes*.html = cramion_docgen (la
#       reflexion de los componentes), pages/cpp-*.html = gen_cpp_api.py (las
#       cabeceras del SDK) y los ejemplos = examples_cpp.py
#   bash .github/scripts/comprobar-generados.sh manual
#       docs/manual = build_manual.py con docs-src
#
# Deja lo regenerado en el arbol de trabajo (git diff lo ensena; git checkout lo
# deshace). Sale con 1 si algo no estaba al dia y con 2 si no pudo comprobarlo.
# Los finales de linea no cuentan (Windows con core.autocrlf o Linux).

set -u

modo="${1:-}"
build="${2:-build-ci}"
python="${PYTHON:-python}"

raiz="$(git rev-parse --show-toplevel 2>/dev/null)" || { echo "no es un repositorio de git"; exit 2; }
cd "$raiz" || exit 2

# Ruta del ejecutable de una herramienta de CramionCore en la carpeta de compilacion.
herramienta() {
    local exe
    for exe in "$build/CramionCore/$1" "$build/CramionCore/$1.exe"; do
        if [ -f "$exe" ]; then
            echo "$exe"
            return 0
        fi
    done
    echo "::error::no esta $build/CramionCore/$1: compila el objetivo $1" >&2
    return 1
}

# Lo que cambio respecto a lo subido en esas rutas (sin contar los finales de
# linea) y los archivos nuevos que no estan en git. Devuelve 0 si hay algo.
# core.safecrlf=false: sin un aviso por archivo cuando los generadores escriben
# LF en un checkout con core.autocrlf (Windows).
cambios() {
    local nuevos
    nuevos="$(git -c core.safecrlf=false ls-files --others --exclude-standard -- "$@")"
    if git -c core.safecrlf=false diff --ignore-cr-at-eol --quiet -- "$@" && [ -z "$nuevos" ]; then
        return 1
    fi
    git -c core.safecrlf=false --no-pager diff --ignore-cr-at-eol --stat -- "$@"
    if [ -n "$nuevos" ]; then
        echo "Archivos nuevos:"
        echo "$nuevos"
    fi
    return 0
}

case "$modo" in
    sdk)
        sdkgen="$(herramienta cramion_sdkgen)" || exit 2
        "$sdkgen" CramionCore/sdk/cramion || exit 2
        if cambios CramionCore/sdk; then
            echo "::error::CramionCore/sdk/cramion no esta al dia: ejecuta cramion_sdkgen CramionCore/sdk/cramion y sube el resultado"
            exit 1
        fi
        echo "SDK de C++ al dia"
        ;;
    docs)
        docgen="$(herramienta cramion_docgen)" || exit 2
        "$docgen" docs-src/pages || exit 2
        "$python" docs-src/gen_cpp_api.py || exit 2
        "$python" docs-src/examples_cpp.py || exit 2
        if cambios docs-src; then
            echo "::error::docs-src no esta al dia con el codigo: ejecuta cramion_docgen docs-src/pages y python docs-src/build_manual.py y sube el resultado"
            exit 1
        fi
        echo "docs-src al dia con el codigo"
        ;;
    manual)
        "$python" docs-src/build_manual.py || exit 2
        if cambios docs/manual; then
            echo "::error::docs/manual no esta al dia con docs-src: ejecuta python docs-src/build_manual.py y sube el resultado"
            exit 1
        fi
        echo "docs/manual al dia con docs-src"
        ;;
    *)
        echo "uso: comprobar-generados.sh sdk|docs|manual [carpeta de compilacion]"
        exit 2
        ;;
esac
