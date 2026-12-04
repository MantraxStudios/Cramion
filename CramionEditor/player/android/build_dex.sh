#!/usr/bin/env bash
# Compila org/cramion/MemoryCallbacks.java a dex y lo deja como arreglo de C++
# en ../AndroidMemoryDex.inc (lo incluye AndroidSupport.cpp). Solo hace falta
# al cambiar el .java. Necesita un JDK (JAVA_HOME) y el SDK de Android
# (ANDROID_HOME o %LOCALAPPDATA%/Android/Sdk) con build-tools y una plataforma.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
sdk="${ANDROID_HOME:-${LOCALAPPDATA:-$HOME}/Android/Sdk}"
platform="$(ls -d "$sdk"/platforms/android-* | sort -V | tail -n 1)"
tools="$(ls -d "$sdk"/build-tools/* | sort -V | tail -n 1)"
javac="${JAVA_HOME:+$JAVA_HOME/bin/}javac"
java="${JAVA_HOME:+$JAVA_HOME/bin/}java"
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
"$javac" --release 8 -nowarn -Xlint:-deprecation -cp "$platform/android.jar" -d "$out/classes" "$here/org/cramion/MemoryCallbacks.java"
"$java" -cp "$tools/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 26 --lib "$platform/android.jar" \
    --output "$out" "$out/classes/org/cramion/MemoryCallbacks.class"
py=""
for p in python3 python; do if "$p" -c "" >/dev/null 2>&1; then py="$p"; break; fi; done
"$py" - "$out/classes.dex" "$here/../AndroidMemoryDex.inc" <<'PY'
import sys
data = open(sys.argv[1], "rb").read()
lines = ["// Generado por android/build_dex.sh desde android/org/cramion/MemoryCallbacks.java: no editar a mano.",
         "// classes.dex (%d bytes) de org.cramion.MemoryCallbacks." % len(data),
         "alignas(4) static const unsigned char kMemoryCallbacksDex[] = {"]
for i in range(0, len(data), 16):
    lines.append("    " + " ".join("0x%02x," % b for b in data[i:i + 16]))
lines.append("};")
open(sys.argv[2], "w", newline="\n").write("\n".join(lines) + "\n")
PY
echo "AndroidMemoryDex.inc: $(wc -c < "$out/classes.dex") bytes de dex"
