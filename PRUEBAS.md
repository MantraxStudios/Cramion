# Pruebas, CI, sanitizers y fuzzing

Cómo se prueban el motor y sus formatos. Las pruebas son ejecutables de consola (sin ventana, sin GPU y sin sonido salvo las marcadas `gpu`) registradas en **CTest**; la CI de GitHub (`.github/workflows/ci.yml`) las compila y las pasa en cada push y pull request.

## CTest

Cada ejecutable de pruebas (`CramionCore/tests`, `CramionCore/tests/native`, `CramionEditor/tests`, `CramionUpdater/tests`) es un test con etiquetas y tiempo máximo. El registro está en `cmake/CramionTests.cmake` (`cramion_test(...)`); una prueba nueva se añade allí con su etiqueta.

| Etiqueta | Qué es | ¿CI? |
|---|---|---|
| `rapidos` | Sin GPU, sin ventana, sin Internet y sin sonido. Segundos. | Sí (Windows; en Linux las del núcleo y el servidor) |
| `lentos` | Sin GPU, pero tardan: compilan scripts de C++ (`CramionCppScriptTests`, `CramionTemplateTests`), generan mundos (`CramionVoxelTests`, `CramionTerrainTests`) o empaquetan un APK (`CramionAndroidBuildTests`). | No (a mano: `ctest --preset todas-sin-gpu`) |
| `editor` | El código del editor (Inspector, historial, terminal...) en consola. | Sí si además es `rapidos` |
| `red` | Abren sockets en `127.0.0.1` (servidor y clientes en el mismo proceso). Nunca salen a Internet. | Sí |
| `gpu` | Necesitan GPU con Vulkan y abren una ventana invisible (`cramion_stereo_check`, `cramion_render_bench`). | **Nunca** |
| `fuzz` | Prueba de humo de los objetivos de libFuzzer (solo con `CRAMION_FUZZ`). | No |

Todas las pruebas corren con `CRAMION_TESTS_SILENT=1`: las que abrirían el dispositivo de audio de verdad (`CramionScriptingTests`) se saltan esa parte y no suena nada.

```bat
:: Compilar todas las pruebas sin GPU (librerías incluidas)
cmake --build build-release --target cramion_tests

:: Las rápidas (lo que pasa la CI)
ctest --preset rapidos
:: o, con cualquier carpeta de compilación:
ctest --test-dir build-release -L rapidos -LE gpu -j 4 --output-on-failure

:: Todas menos las de GPU (también las lentas)
ctest --preset todas-sin-gpu

:: Las de GPU, a mano y en un PC con GPU (abren una ventana invisible)
ctest --preset gpu
```

`cramion_tests_rapidos` compila solo las de la etiqueta `rapidos` (lo que usa el build con sanitizers).

**Límites de tiempo.** Las comprobaciones de rendimiento (ms por frame, por chunk...) usan `CramionCore/tests/TestTiming.h`: las que se pueden repetir toman la mejor de varias tandas (una pausa del sistema no hace fallar la prueba; un código lento de verdad sigue fallando con el mismo límite) y el límite se multiplica por 16 en los builds con sanitizers (ASan llega a ir 14 veces más lento en los frames de World Partition con 20000 objetos) y por `CRAMION_TESTS_TIME_SCALE` si se pone (por ejemplo `2` en un PC con otras compilaciones en marcha). Sin sanitizers ni la variable, los límites son los de siempre; cuando hay factor, la prueba lo escribe.

## CI (GitHub Actions)

`.github/workflows/ci.yml`, en cada push a `main`, `horizonz-*`, `rm-*`, `rm2-*` y `v3-*`, en los pull requests y a mano (*Run workflow*):

- **Windows** (preset `ci-windows`, carpeta `build-ci`): LLVM/Clang + Ninja + Vulkan SDK de LunarG (`glslc` y `shaderc_shared.dll`). Compila todos los shaders (`CramionFX_shaders`: los normales con `--target-env=vulkan1.3` y los del **modo compatible** con `vulkan1.0 -DCRAMION_COMPAT=1`), las librerías y todas las pruebas sin GPU. Después comprueba lo generado con `.github/scripts/comprobar-generados.sh` y pasa `ctest --preset ci-windows` (las `rapidos`); cada paso se ve aunque falle otro:
  - `sdk`: **`cramion_sdkgen CramionCore/sdk/cramion` no cambia nada** (si falla: regenerar el SDK y subirlo).
  - `docs`: **el manual al día con el código**: `cramion_docgen docs-src/pages` (la referencia de componentes, de la reflexión), `gen_cpp_api.py` (la API de C++, de las cabeceras del SDK) y `examples_cpp.py` no cambian nada en `docs-src`. `cramion_docgen` escribe las páginas `componentes*.html` enteras: lo que se escriba a mano en ellas se pierde al regenerarlas; la introducción de cada componente va en `intros()` de `CramionCore/tools/DocGen.cpp` y la ayuda de cada propiedad, en su `reflect`.
  - `manual`: `build_manual.py` no cambia nada en `docs/manual`. Fuera de `main` solo avisa (el paso sale en amarillo): las ramas de trabajo cambian `docs-src` y `docs/manual` se regenera al integrarlas.
- **Linux** (preset `ci-linux`): Clang + Ninja; compila `CramionCore`, `CramionServer`, `crwpack` y las pruebas del núcleo y del servidor (`LINUX_TESTS` en el workflow) y las pasa.
- **ASan + UBSan** (Windows, preset `clang-asan`, carpeta `build-asan`): compila `cramion_tests_rapidos` con los sanitizers y pasa `ctest --preset rapidos-asan` (ver abajo).
- **Android** (presets `android-arm64` y `android-armv7`, carpetas `build-ci-android-arm64` y `build-ci-android-armv7`): instala el NDK fijado (`ANDROID_NDK_VERSION`, el mismo que en local) y compila el runtime de cada ABI (`libmain.so` y `libcramion_scripthost.so`) con los mismos argumentos que usa el editor al exportar (`cramion_android_<abi>` en `CMakeLists.txt`). No se empaqueta ni se ejecuta (no hay móvil en los runners).
- Caché de compilación con sccache (Windows y Android) y ccache (Linux). Si una prueba falla se sube `LastTest.log`.

**Cómo verla funcionar.** Corre en GitHub al subir una de esas ramas (`git push origin <rama>`) o al abrir un pull request; en el repositorio, pestaña **Actions** > **CI** > la ejecución de la rama: un job por plataforma (Windows, Linux, ASan, Android arm64-v8a y armeabi-v7a) con el registro de cada paso y, si falla una prueba, `LastTest.log` en *Artifacts*. Con la CLI de GitHub: `gh workflow run ci.yml --ref <rama>` (a mano, sin push nuevo), `gh run list --workflow ci.yml --branch <rama>`, `gh run watch` y `gh run view --log-failed`.

**Lo mismo en local**, paso a paso (Windows; desde Git Bash para los `.sh`):

```bat
cmake --preset ci-windows
cmake --build --preset ci-windows --target CramionFX_shaders
cmake --build --preset ci-windows --target cramion_tests CramionServer crwpack cramion_sdkgen cramion_docgen
bash .github/scripts/comprobar-generados.sh sdk build-ci
bash .github/scripts/comprobar-generados.sh docs build-ci
bash .github/scripts/comprobar-generados.sh manual
ctest --preset ci-windows

:: Android (ANDROID_NDK_HOME = carpeta del NDK, p. ej. %LOCALAPPDATA%\Android\Sdk\ndk\30.0.16248370)
cmake --preset android-arm64
cmake --build --preset android-arm64
cmake --preset android-armv7
cmake --build --preset android-armv7
```

`comprobar-generados.sh` deja lo regenerado en el árbol de trabajo (`git diff` lo enseña, `git checkout -- <ruta>` lo deshace) y sale con 1 si algo no estaba al día. Los finales de línea no cuentan.

## Sanitizers (ASan + UBSan)

`-DCRAMION_SANITIZE=ON` (preset `clang-asan`, carpeta `build-asan`) compila todo el motor y sus dependencias con AddressSanitizer y UndefinedBehaviorSanitizer (`cmake/CramionSanitize.cmake`). Apagado por defecto: sin la opción, el build no cambia.

```bat
cmake --preset clang-asan
cmake --build --preset clang-asan        :: cramion_tests_rapidos
ctest --preset rapidos-asan
```

- Solo con Clang. En Windows, ASan necesita el CRT de Release: `Release` o `RelWithDebInfo`, nunca `Debug`.
- CTest pone en el `PATH` la carpeta de `clang_rt.asan_dynamic-x86_64.dll` y usa `ASAN_OPTIONS=detect_leaks=0:halt_on_error=1:abort_on_error=0:windows_hook_rtl_allocators=0` y `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1` con las supresiones de `cmake/ubsan.supp` (el primer error hace fallar la prueba). `cmake/*.supp` va con LF también en Windows (`.gitattributes`): el lector de supresiones de LLVM no acepta una línea en blanco con CRLF y para cada prueba al empezar ("failed to parse suppressions").
- Fuera de CTest, el `.exe` necesita esa DLL al lado o en el `PATH` (`C:\Program Files\LLVM\lib\clang\<versión>\lib\windows`).
- Del grupo `undefined` se quita `function` (llamadas por puntero a funciones C de terceros con prototipos compatibles pero no idénticos). `cmake/ubsan.supp` solo tiene avisos de dependencias (ENet, Detour), nunca del código de Cramion.
- **En Windows, sin la pila falsa de use-after-return** (`-fsanitize-address-use-after-return=never`). Con el modo por defecto (`runtime`), Clang reserva el marco de ASan de cada función con un `alloca` dinámico y entonces ajusta `rsp` alrededor de cada llamada, también dentro de los *funclets* de los `catch`, cuya información de unwind no lo describe. Una excepción que sale de un `catch` (`throw;`, lanzar otra o llamar a algo que lanza) desenrolla mal ese funclet y `__CxxFrameHandler3` lee basura: *access violation* en `VCRUNTIME140.dll` o `terminate` (código `0xC0000409`). Es lo que tiraba con ASan las pruebas de la consola (`guarded()` relanza) y de VisualScriptRuntime (relanza `Suspend`). Se reproduce en diez líneas: una función con un array local que se pasa a otra (para que ASan le ponga marco) y `try { try { throw X{}; } catch (X&) { throw; } } catch (X&) {}`; no depende de `ASAN_OPTIONS`, el mismo código sin instrumentar enlazado con el runtime de ASan funciona y con `never` (o `-mllvm -asan-stack=0`) desaparece. La prueba `excepciones` de `CramionCoreTests` lo vigila. No se pierde nada: en Windows la pila falsa ya estaba apagada por defecto (`detect_stack_use_after_return=0`).
- Los límites de tiempo de dentro de las pruebas van multiplicados por 16 (`TestTiming.h`) y el tiempo máximo de cada prueba en CTest, por 8: aquí se buscan errores de memoria, no rendimiento.

## Fuzzing (libFuzzer)

`-DCRAMION_FUZZ=ON` (preset `clang-fuzz`, carpeta `build-fuzz`; implica `CRAMION_SANITIZE`) añade la cobertura de libFuzzer a todo el código y compila un objetivo por cada formato que llega de fuera (`CramionCore/fuzz`):

| Objetivo | Formato | Qué ejercita |
|---|---|---|
| `cramion_fuzz_crwpack` | `.crwpack` (Store) | cabecera, manifiesto, índice, bloques zstd, CRC, extracción |
| `cramion_fuzz_datapack` | `.datapack` y `.crpack` | índice, entradas zstd, manifiesto, montaje en un `Assets` temporal |
| `cramion_fuzz_scene` | `.crscene` / `.crprefab` (JSON) | `deserializeWorld` (y la ida y vuelta), `parseSceneText` + `restoreParsedEntities`, `pasteEntities` |
| `cramion_fuzz_crdata` | `.crdata` | cabecera, modelos (completo y solo geometría), cielos HDR |
| `cramion_fuzz_net` | paquetes de red | `decodeValue`, `decodePosition` y la sesión (`NetworkSession::receiveForTest`) como servidor y como cliente |

Las semillas no están en el repositorio: cada objetivo las escribe con `--seeds=<carpeta>` (o `CRAMION_FUZZ_SEEDS`) a partir del formato actual, así siguen al formato si cambia.

```bat
cmake --preset clang-fuzz
cmake --build --preset clang-fuzz        :: cramion_fuzz
cd build-fuzz\fuzz
cramion_fuzz_scene --seeds=corpus\scene corpus\scene -max_total_time=600 -timeout=30 -rss_limit_mb=4096
:: humo: 20 s por objetivo
ctest --preset fuzz
```

Un fallo deja el caso en `fallo_<objetivo>_crash-...`; se reproduce con `cramion_fuzz_<objetivo> <archivo>`. Los objetivos que leen archivos escriben cada entrada en `%TEMP%\cramion_fuzz_<pid>` y no escriben nada fuera de esa carpeta.

## Dependencias con versión fija

Todas las dependencias de FetchContent van a una etiqueta de versión o a un commit concreto (stb y FidelityFX FSR 1 por URL del commit con su SHA256). Para subir una: cambiar el commit/etiqueta y, si es una URL, su `URL_HASH` (`cmake -E sha256sum <archivo>`), y actualizar `THIRD_PARTY_NOTICES.md`.
