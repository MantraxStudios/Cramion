# NOTAS RM2-ci (segunda tanda del ROADMAP, bloque "ci")

Rama `rm2-ci` (worktree `Cramion-rm2-ci`), sobre `main` dd0e5ca. Retoma el trabajo a medias del 18/11
(c12d989, sin compilar ni revisar): se ha revisado entero, se ha quedado lo bien encaminado, se ha
corregido lo que no y se ha terminado. Sin `git push`.

El 04/12 la sesion se corto (limite de uso) con todo hecho salvo el ultimo paso (`KeyframeTests.cpp`
sin commit) y estas notas a medias. El 06/12 se reviso lo hecho (todo bien encaminado: ver los
commits), se paso todo otra vez con el PC mucho mas cargado y se arreglaron los dos huecos que salieron
(la captura del tiron del perfilador dependia de los tiempos de la parte anterior y el tiempo maximo
de `CramionFeatures21Tests` en CTest era corto con carga).

## Entrada para CHANGELOG.md

```markdown
### CI y calidad (segunda tanda): ASan en verde, Android en la CI y las pruebas que fallaban
- **ASan + UBSan en verde** (`ctest --preset rapidos-asan`):
  - **Excepciones con ASan en Windows**: las pruebas de la consola y de VisualScriptRuntime se caian con ASan (access violation en `VCRUNTIME140.dll` o `0xC0000409`). No era de su codigo: con el modo por defecto de use-after-return (`runtime`), Clang reserva el marco de ASan de cada funcion con un `alloca` dinamico y ajusta `rsp` alrededor de cada llamada tambien dentro de los funclets de los `catch`, cuya informacion de unwind no lo describe; una excepcion que sale de un `catch` (`throw;`, lanzar otra o llamar a algo que lanza) desenrolla mal y `__CxxFrameHandler3` lee basura. El build con sanitizers en Windows va ahora con `-fsanitize-address-use-after-return=never` (`cmake/CramionSanitize.cmake`; no se pierde nada: en Windows la pila falsa ya estaba apagada por defecto). Prueba nueva en `CramionCoreTests` (`excepciones`: relanzar, lanzar otra y una llamada que lanza desde un `catch`).
  - **miniaudio 0.11.26** (antes 0.11.25): uso de memoria ya liberada en el gestor de recursos al fallar la carga de un sonido (`ma_resource_manager_data_buffer_node_acquire`), visto con ASan. La 0.11.26 lo corrige ("Resource Manager: Fixed a possible crash when loading fails") y trae otros arreglos de la libreria: ya no corta el final de los sonidos, sin saltos al suavizar el volumen, inicios programados bien y AAudio (Android) sin caidas al cambiar de salida. `THIRD_PARTY_NOTICES.md` al dia.
  - **Supresiones de UBSan con LF**: `cmake/*.supp` va con LF tambien en Windows (`.gitattributes`). Con CRLF (`core.autocrlf`), el lector de LLVM no acepta la linea en blanco ("failed to parse suppressions") y todas las pruebas con sanitizers se paraban al empezar.
  - **Corrutinas de C++ con UBSan**: en la promesa de `Task` (SDK, `Coroutine.h`) la base vacia `TaskResult<void>` va delante de `CoPromiseBase`. Detras, en el ABI de MSVC quedaba justo al final del objeto y UBSan daba por error cada `co_return` ("member call ... with insufficient space"). Solo cambia el orden de las bases dentro de la DLL de los scripts.
  - **Tiempos con sanitizers y con el PC cargado** (`CramionCore/tests/TestTiming.h`, nuevo): las comprobaciones de rendimiento de World Partition, navegacion y los mundos voxel (y sus `.inc`) toman la mejor de varias tandas donde hace falta y su limite se multiplica por 16 con sanitizers y por `CRAMION_TESTS_TIME_SCALE` si se pone (PC cargado); el tiempo maximo de cada prueba en CTest, por 8 con sanitizers. Los escenarios del perfilador (`CramionOptimizationTests`: estadisticas, captura de un tiron, carga y PC lento) miden cuanto para el sistema el hilo en cada frame simulado y repiten los intentos en los que lo paro; la comparacion de la cache de `CramionKeyframeTests` con la via lenta toma la mejor de varias tandas alternadas. `CramionFeatures21Tests` (hornea lightmaps con todos los hilos) tiene 300 s de tiempo maximo en CTest. Sin sanitizers, sin la variable y sin carga, los limites y las comprobaciones son los de siempre.
  - Objetivo `cramion_tests_rapidos` (solo las `rapidos` sin GPU): lo compila el preset `clang-asan`.
- **CI**: job **Android** (presets nuevos `android-arm64` y `android-armv7`: `libmain.so` y `libcramion_scripthost.so` de cada ABI con el NDK fijado, como los compila el editor), job **ASan + UBSan** (`cramion_tests_rapidos` y `ctest --preset rapidos-asan`) y **el manual al dia** en Windows: `cramion_docgen` + `gen_cpp_api.py` + `examples_cpp.py` sin diferencias en `docs-src` y `build_manual.py` sin diferencias en `docs/manual` (fuera de `main` solo avisa). Las comprobaciones de lo generado estan en `.github/scripts/comprobar-generados.sh` (`sdk`, `docs`, `manual`) y se pasan igual en local. Tambien en las ramas `rm2-*` y `v3-*`.
- **Manual**: la referencia de componentes de `docs-src` regenerada con `cramion_docgen` (le faltaban los componentes y propiedades de la tanda anterior: Outline, UIEventTrigger, PartitionObject, las Rejillas y Data Layers del World Partition...). Lo que estaba escrito a mano en esas paginas (y se perdia al regenerarlas) pasa a `CramionCore/tools/DocGen.cpp` (introducciones de TerrainGrid, VfxGroup, WorldPartition, VoxelWorld y AudioSource) y la ayuda del modo de tonemapping, a su propiedad. `docs-src/build_manual.py` calcula el `?v=` de `manual.css` sin contar los finales de linea (con `core.autocrlf` salia otro y cambiaban todas las paginas). Pagina "Pruebas automaticas": las pruebas del propio motor y la CI.
- **Pruebas que fallaban antes de la tanda** (ninguna era un fallo del motor; los mundos no cambian):
  - `CramionFeatures21Tests`: la densidad de las cartas del lightmap descuenta el redondeo de xatlas a texeles enteros (cartas pequenas: 1,27 y 1,34 por encima de 1,25) y la prueba de rebotes compara 3 rebotes con 1 (con solo un suelo y una pared, el 2.o rebote no vuelve a la pared: 0,651 frente a 0,652 era ruido).
  - `CramionVoxelTests`: las huellas del mundo con densidad 1 son las del mundo de hoy (cambiaron a proposito con ARBOLES-HZ, CIUDADES, NATURALEZA-HZ y RAMAS-HZ); las charcas con nenufares se buscan alrededor del sitio del pantano (en sus 5 x 5 chunks ya no hay) y el terreno lejano se compara en una columna con su superficie natural (el sitio del pantano cae en el suelo aplanado de una estructura y el del otono en una boca de las cuevas inmensas).
- `PRUEBAS.md`: CI nueva, como verla funcionar y como pasarla en local, limites de tiempo, supresiones con LF, donde va el texto de la referencia de componentes, la causa de las excepciones con ASan y lo que pasa con las excepciones en el build de fuzzing.
```

## Commits (rama rm2-ci, sobre main dd0e5ca)

- c12d989 trabajo a medias del 18/11 (tal cual quedo; revisado en los siguientes).
- beb1e94 manual sin ruido: del trabajo a medias, en `docs/manual` solo quedan los cambios reales de la API de C++ (el `?v=` de `manual.css` cambiaba en las 138 paginas por los finales de linea).
- 47d5d9f excepciones con ASan en Windows (`-fsanitize-address-use-after-return=never`, prueba `excepciones`) y objetivo `cramion_tests_rapidos`.
- c606bb3 CI con Android, ASan y el manual al dia; `comprobar-generados.sh`; como verla funcionar (`PRUEBAS.md`).
- 0622d19 `CramionVoxelTests` al dia con el mundo de hoy (sin cambiar los mundos).
- fbdd8e3 referencia de componentes del manual al dia (`cramion_docgen`, introducciones en `DocGen.cpp`).
- 431b412 ASan + UBSan sin falsos fallos (supresiones con LF, orden de las bases de la promesa de `Task`, tiempos con sanitizers).
- 6435e66 perfilador en las pruebas sin fallos por el PC cargado (`OptimizationTests`).
- 9fb4116 `CramionKeyframeTests` sin fallos por el PC cargado (la mejor de hasta 5 tandas alternadas); `PRUEBAS.md` (comparaciones de tiempo y excepciones en el build de fuzzing).
- 159dc9a la captura de un tiron del perfilador como escenario con reintentos y sus propios frames (`profilerHitch`); `CramionFeatures21Tests` con 300 s en CTest.
- (el ultimo) estas notas.

## Archivos tocados (desde main)

CI y compilacion:
- `.github/workflows/ci.yml`: jobs nuevos `asan` (Windows, ASan + UBSan) y `android` (matriz arm64-v8a / armeabi-v7a con el NDK fijado); en `windows`, los pasos `sdk`, `docs` y `manual` (cada uno se ve aunque falle otro; `manual` solo avisa fuera de `main`); ramas `rm2-*` y `v3-*`.
- `.github/scripts/comprobar-generados.sh` (nuevo, con LF): `sdk <build>`, `docs <build>` y `manual`; lo mismo en la CI y en local.
- `.gitattributes`: `.github/scripts/*.sh` y `cmake/*.supp` con LF tambien en Windows.
- `CMakePresets.json`: presets `android-arm64` y `android-armv7` (configurar y compilar `main` + `cramion_scripthost`, carpetas `build-ci-android-*`); el preset de compilacion `clang-asan` compila `cramion_tests_rapidos`.
- `cmake/CramionSanitize.cmake`: en Windows, `-fsanitize-address-use-after-return=never`.
- `cmake/CramionTests.cmake`: objetivo `cramion_tests_rapidos`; con `CRAMION_SANITIZE`, el `TIMEOUT` de cada prueba x8; `CramionFeatures21Tests` con `TIMEOUT 300` (como `CramionTerrainTests`); los comentarios de la etiqueta `lentos` y del build de fuzzing.
- `CramionCore/CMakeLists.txt`: miniaudio 0.11.26. `THIRD_PARTY_NOTICES.md`: la version y el porque.

Motor (sin cambios de comportamiento en el juego ni en el editor):
- `CramionCore/sdk/cramion/Coroutine.h`: orden de las bases de `Task<T>::promise_type`.
- `CramionCore/src/ecs/Components.cpp`: texto de ayuda del modo de tonemapping (Inspector y referencia).
- `CramionCore/tools/DocGen.cpp`: introducciones de AudioSource, VoxelWorld, WorldPartition, TerrainGrid y VfxGroup.

Pruebas:
- `CramionCore/tests/TestTiming.h` (nuevo): `timeScale()`, `budgetMs()`, `bestOfMs()`.
- `CoreTests.cpp` (`excepciones`), `LightmapTests.inc` (`CramionFeatures21Tests`), `VoxelTests.cpp`, `VoxelDimensionTests.cpp`, `VoxelLushTests.inc`, `VoxelStructureTests.inc`, `WorldPartitionTests.cpp`, `NavigationTests.cpp`, `OptimizationTests.cpp` (escenarios con reintentos: estadisticas, tiron, carga y PC lento), `KeyframeTests.cpp`.

Manual y documentos:
- `docs-src/pages/componentes*.html` (11 paginas, regeneradas con `cramion_docgen`), `docs-src/pages/cpp-*.html` (9, `gen_cpp_api.py`: la API de C++ de la tanda anterior), `docs-src/pages/pruebas.html` (las pruebas del propio motor y la CI), `docs-src/pages.json`, `docs-src/build_manual.py`.
- `docs/manual/cpp-*.html` y `docs/manual/search.js`: del trabajo a medias, solo los cambios reales de la API de C++. El resto de `docs/manual` no se ha regenerado (regla de la tanda): se regenera al integrar.
- `PRUEBAS.md`.

## CVars, variables de entorno, CMake y API

- CVars: ninguna nueva ni cambiada.
- Variables de entorno: `CRAMION_TESTS_TIME_SCALE` (solo las pruebas; un valor > 1 multiplica los limites de tiempo; no la pone nadie por defecto, ni CTest ni la CI).
- CMake: objetivo `cramion_tests_rapidos`; presets `android-arm64` y `android-armv7` (configurar y compilar); con `CRAMION_SANITIZE`, en Windows `-fsanitize-address-use-after-return=never` y el `TIMEOUT` de CTest x8.
- API de scripts: nada nuevo (`cramion_sdkgen` sin diferencias). `Coroutine.h` solo cambia el orden de dos bases de la promesa de `Task`: es interno del SDK, la DLL de los scripts se compila con su cabecera y el planificador de corrutinas (`ScriptMain.cpp`) va en la misma DLL; no hay nada en la frontera con el motor que dependa de esa disposicion.
- Serializacion, escenas, prefabs, `.crdata`, mundos: nada cambia (no se ha tocado ningun lector, escritor ni el generador de mundos).

## Pruebas y resultados

Todo en este PC con otros bloques de la tanda compilando y pasando pruebas a la vez: el 04/12, 2 o 3 compilaciones; el 06/12, unos 15 agentes y la CPU al 100 % durante ratos (por eso los tiempos cambian tanto de una pasada a otra).

- `ctest --test-dir build-rm -L rapidos -LE gpu -j 2` (Release) con el codigo final (159dc9a): **67 de 67** (89 s, 06/12, sin `CRAMION_TESTS_TIME_SCALE`).
  - Antes, el mismo dia, dos pasadas con el PC saturado fallaron solo por tiempos: World Partition (frame con todo cargado 2,01 y 4,09 ms frente a 2; con menos carga, 0,80 ms), Navigation (mover una caja: frame de 61,7 ms frente a 16; con menos carga, 0,97 ms), `CramionFeatures21Tests` por el tiempo maximo de CTest (120 s; sola tardo 9 minutos y con ASan 100 s: de ahi los 300 s) y la captura del tiron del perfilador (el frame de 15 ms no era un tiron porque los frames de antes habian salido a 7 ms: arreglado en 159dc9a). Con `CRAMION_TESTS_TIME_SCALE=4`, World Partition y Navigation pasan aunque el PC este asi.
  - El 04/12: 67 de 67 con el codigo de 431b412 (200 s); en otra pasada con 6435e66 fallo una vez `CramionKeyframeTests` ("la cache es mas rapida que la via lenta": 1124 frente a 837 us por frame con el PC cargado; sin carga, la cache va 3 veces mas rapida: 220-350 frente a 760-1030 us), arreglado en 9fb4116.
- `ctest --preset rapidos-asan` (ASan + UBSan, `build-asan`) con el codigo final: **67 de 67** (06/12): 65 de 65 sin `CramionKeyframeTests` ni `CramionOptimizationTests` (741 s) y esas dos, recompiladas, despues: 2 de 2 (`CramionOptimizationTests` 45 comprobaciones sin fallos, el tiron al primer intento; `CramionKeyframeTests` 50, con la cache a 1263 us por frame frente a 24962 de la via lenta). El 04/12, con el codigo de 6435e66: 67 de 67 (810 s; `CramionOptimizationTests` repitio un intento: el sistema paro el hilo 53,6 ms).
- `CramionOptimizationTests` (Release): el 04/12, 4 de 4 seguidas con 3 compilaciones a la vez (los intentos repetidos coincidieron con paradas del hilo de 14 a 25 ms); el 06/12, con el escenario del tiron nuevo, 3 de 3 seguidas (45 comprobaciones; el tiron de 15 ms guarda su captura y el aviso dice "Carga").
- `CramionFeatures21Tests`: 243 de 243 (Release y ASan).
- `CramionCppScriptTests` (`lentos`, Release, 06/12): **100 %** (93 s). Compila un script de C++ de verdad con el compilador incluido y el SDK del arbol (el `Coroutine.h` nuevo): `startCoroutine`, `co_await` de una `Task<int>` con su resultado, `waitSeconds`... En una pasada anterior, con el PC saturado, fallaron 2 de 90 comprobaciones de formatear con el clang-format incluido (error vacio: clang-format no termino en sus 20 s o no llego a arrancar); nada que ver con este bloque y a la siguiente paso. `CramionCoroutineTests` (rapidas) tambien prueba `Task<int>` con `co_return`, en Release y con ASan + UBSan.
- `CramionVoxelTests` (`lentos`, Release): 307 de 307 con `CRAMION_TESTS_TIME_SCALE=4`. Sin el factor y con 3 compilaciones a la vez fallaban 6 comprobaciones de tiempo (chunks de una plaza hostil 5,9 ms de media frente a 4; peor frame del terreno lejano 76 ms la primera vez frente a 4): es la carga (con el factor, 6,05 y 5,13 ms).
- Lo generado: `comprobar-generados.sh sdk build-rm` y `docs build-rm`: al dia. `manual`: `build_manual.py` funciona y solo cambia lo que toca (las `componentes*.html`, `pruebas.html` y `search.js`, que se regeneran al integrar).
- CI (`ci.yml`): YAML valido y comprobado en local con un script (forma del workflow, `env.*` y `matrix.*` definidos donde se usan, presets de `cmake --preset` / `--build --preset` / `ctest --preset` existentes y del tipo correcto, scripts del repositorio existentes y cada `--target` existente: 3166 objetivos de `build-fuzz`); el 06/12, otra vez con PyYAML (4 jobs: `windows`, `linux`, `asan` y `android` con su matriz de 2 ABI) y cada objetivo de los jobs en `build-rm`, `build-asan` y `build-ci-android-arm64`. Comandos pasados en local: `cmake --build` de los objetivos del job de Windows (`cramion_tests`, `CramionServer`, `crwpack`, `cramion_sdkgen`, `cramion_docgen`), `comprobar-generados.sh` (los tres), `ctest` de las rapidas, el build y `ctest --preset rapidos-asan` y los dos presets de Android (`cmake --preset android-arm64` / `android-armv7` y `cmake --build --preset ...`: `libmain.so` y `libcramion_scripthost.so` de cada ABI con el NDK 30.0.16248370, el 04/12 con el codigo de 6435e66; lo que vino despues solo cambia pruebas y su registro en CTest, que no entran en el runtime de Android). No se ha podido pasar en local: el job de Linux (no hay Linux aqui) ni las acciones de GitHub (instalar LLVM con choco, el Vulkan SDK, sccache y el NDK con `sdkmanager`).
- Fuzzing (`build-fuzz`, preset `clang-fuzz`, 600 s por objetivo, uno detras de otro con `bajo.sh`, semillas con `--seeds`):

| Objetivo | Ejecuciones | Por segundo | Cobertura (aristas) | Memoria maxima | Fallos |
|---|---|---|---|---|---|
| `cramion_fuzz_crwpack` | 17059 | 28 | 2630 | 334 MB | ninguno |
| `cramion_fuzz_datapack` | 11094 | 18 | 3389 | 164 MB | ninguno |
| `cramion_fuzz_scene` | 86413 | 143 | 4775 | 237 MB | ninguno |
| `cramion_fuzz_crdata` | 36069 | 60 | 747 | 621 MB | ninguno |
| `cramion_fuzz_net` | 1598894 | 2660 | 1716 | 641 MB | ninguno |

  Los objetivos que leen archivos van lentos en Windows (cada entrada se escribe en un temporal y se lee del disco: 18-28 por segundo). La memoria sube con las ejecuciones sobre todo por la cuarentena de ASan (256 MB por defecto) y el corpus; ninguno llego al limite (`-rss_limit_mb=4096`). En Windows no hay LeakSanitizer: las fugas no se vigilan aqui. Nada que arreglar: los 5 sin un solo fallo ni caso guardado (`fallo_*`).

## Pendiente y por que

- **Ver la CI funcionando en GitHub**: no se puede sin `git push` (prohibido en la tanda). Al subir la rama (`rm2-*` esta en los disparadores) o a mano con *Run workflow*: pestana *Actions* del repositorio, workflow "CI", con los jobs `Windows (Clang + Ninja)`, `Linux (CramionCore + servidor)`, `Windows ASan + UBSan (pruebas rapidas)` y `Android (arm64-v8a)` / `Android (armeabi-v7a)`; si una prueba falla, el registro de CTest se sube como artefacto (`ctest-windows`, `ctest-linux`, `ctest-asan`). Detalle (tambien con `gh`) en `PRUEBAS.md`, seccion "CI (GitHub Actions)", "Como verla funcionar".
- **`docs/manual` sin regenerar** (regla de la tanda: solo `docs-src`). Al integrar: `python docs-src/build_manual.py` y subir el resultado; si no, el paso `manual` de la CI avisa (y en `main` falla).
- **Las paginas `componentes*.html` de `docs-src`** salen enteras de `cramion_docgen`: si otros bloques de la tanda tocan la reflexion o `DocGen.cpp`, al integrar se regeneran (`cramion_docgen docs-src/pages`) en vez de resolver conflictos a mano.
- **El job de Linux** no se ha pasado en local (no hay Linux en este PC); no se ha cambiado salvo lo que ya hacia.
- **Tiempos con el PC saturado sin la variable**: en Release, con la CPU al 100 % por otros procesos, World Partition puede pasar de su limite (el 06/12: 2,01-4,09 ms frente a 2; sin esa carga, 0,80) y Navigation pasaba (61,7 ms frente a 16; sin carga, 0,97; desde la revision su frame se mide hasta 3 veces). Para eso esta `CRAMION_TESTS_TIME_SCALE` (con 4 pasan). Que `TestTiming.h` detecte sola la carga (la CPU que usan otros procesos mientras se mide) se ha descartado: necesitaria `windows.h` en una cabecera que incluyen pruebas con nombres como `near`/`far`, y en la CI (4 vCPU, `-j 2`) dejaria sin comprobar el tiempo justo cuando la otra prueba usa todos los hilos.
- **Fuzzing mas largo**: 10 minutos por objetivo es poco para los formatos con CRC (`crwpack`, `datapack`); la CI no lo corre (solo hay prueba de humo con `ctest --preset fuzz`).
- **Excepciones en el build de fuzzing** (Windows): con `-fsanitize=fuzzer`, Clang rompe algunos `catch` (en un programa de pocas lineas, `catch (const std::exception& e)` con `e.what()` se cae). Es del compilador (no se ha encontrado una combinacion de opciones de cobertura que lo arregle entero); esta documentado en `PRUEBAS.md` y en el comentario de `cmake/CramionTests.cmake`. En los 5 objetivos no ha salido.

## Riesgos

- **miniaudio 0.11.26**: ademas del arreglo, cambios de la libreria que se oyen (a mejor): ya no corta el final de los sonidos (`ma_sound`), suaviza el volumen sin saltos (tambien en SSE2 y multicanal), arregla una carrera al cambiar el volumen de un sonido o grupo mientras suena, respeta los inicios programados de los nodos y en Android (AAudio) no se cae al cambiar de salida y conserva los ajustes al reabrir. Lista completa en `CHANGES.md` de miniaudio (v0.11.26). Probar a mano.
- **`Coroutine.h`**: los scripts de C++ ya compilados con el SDK anterior siguen funcionando (todo va dentro de su DLL); al recompilarlos cogen el orden nuevo. Si un script propio convirtiera entre la promesa y `CoPromiseBase` por direccion (`reinterpret_cast`, `coroutine_handle<...>::from_address`) en vez de por tipo, con `Task<T>` con resultado cambiaria (`CoPromiseBase` ya no va al principio); en el motor y el SDK no hay ninguno.
- **Limites de tiempo**: con sanitizers van x16 y en CTest x8: en ASan no se vigila el rendimiento (eso es del build de Release). `CramionOptimizationTests` puede dejar comprobaciones "sin comprobar" (solo las que dependen del tiempo, desde la revision) solo si el sistema para el hilo en los 12 intentos (PC muy cargado); sin carga se comprueba siempre. Con los 300 s de `CramionFeatures21Tests`, si esa prueba se colgara CTest tardaria 5 minutos en cortarla (antes 2).
- **CI sin estrenar**: las acciones de terceros (`jakoch/install-vulkan-sdk-action`, `hendrikmuhs/ccache-action`, `seanmiddleditch/gha-setup-ninja`), `choco upgrade llvm` (en el runner puede ser otra version que la local) y el NDK por `sdkmanager` (con el Java 17 del runner, `JAVA_HOME_17_X64`) no se pueden probar sin subir la rama. Lo primero que hay que mirar en la primera pasada.
- **Integracion**: `docs-src/pages/componentes*.html` y `PRUEBAS.md` los pueden tocar otros bloques (ver Pendiente).

## Que probar a mano (GPU / editor)

- **Audio** (miniaudio 0.11.26): sonidos cortos (disparos, pasos: que se oigan enteros), musica en bucle y que termina, fundidos de volumen (buses, ducking, instantaneas, `AudioSource` con el volumen animado), audio de un VideoPlayer y un sonido que no existe o no se puede leer (no debe pasar nada, solo el aviso en la consola). En Android: conectar y quitar auriculares o Bluetooth con el juego sonando.
- **Scripts de C++ con corrutinas** (`Task<>`, `co_await`, `co_return`, `startCoroutine`): compilar y jugar una escena con ellas (por ejemplo las plantillas) despues de recompilar los scripts.
- **Inspector**: la ayuda del modo de tonemapping (AgX, AgX Punchy/ACES) en el componente de postproceso.
- **Manual** (despues de regenerar `docs/manual` al integrar): las paginas de componentes (AudioSource con el parrafo del VideoPlayer, VoxelWorld con "Arboles y espacio para pelear", WorldPartition, TerrainGrid y VfxGroup) y "Pruebas automaticas".
- **CI**: la primera pasada en GitHub (ver Pendiente).

## Revision (revisor independiente, sobre f9a7549)

Revisado el diff `main...rm2-ci` entero (CI, presets, sanitizers, pruebas, manual) contra lo pedido (los 5 puntos) y contra estas notas. Todo lo pedido esta: ASan + UBSan en verde con la causa real de cada fallo, las pruebas que fallaban antes de la tanda arregladas con su porque, la CI con Android, el manual y ASan, el fuzzing y el manual sin ruido. Commits de la revision: 61dd464 (pruebas) y el de esta seccion (CI y notas).

Comprobado y correcto (sin cambios):
- **Excepciones con ASan**: la causa es la de las notas. La prueba `excepciones` de `CramionCoreTests` copiada a un programa suelto y compilada con las opciones de `build-asan` (clang 23.1.4, `-O3`, ASan + UBSan, CRT dinamico): con el modo por defecto (`runtime`) se cae las 3 veces al relanzar desde el `catch` (access violation en `VCRUNTIME140.dll`, desde el `throw;` de `throwFromCatch`); con `-fsanitize-address-use-after-return=never` pasa las 3. La prueba nueva vigila de verdad el fallo.
- **miniaudio 0.11.26** (etiqueta `0.11.26`, 877ea4a): en `ma_resource_manager_data_buffer_node_acquire`, al fallar la carga, la 0.11.25 leia `pDataBufferNode->isDataOwnedByResourceManager` despues de `ma_free(pDataBufferNode)`; la 0.11.26 lo guarda antes. `THIRD_PARTY_NOTICES.md` al dia.
- **`CramionFeatures21Tests`**: xatlas (`PackCharts`, `xatlas.cpp` hacia la linea 8349) estira cada carta a un numero entero de texeles (`ftoi_ceil`; `blockAlign` esta apagado en `LightmapUnwrap.cpp`, asi que no hay mas redondeo). Las dos cartas que pasaban de 1,25 son de 3 x 6 y 8 x 1 texeles (margen x1,80 y x2,29); en las grandes el margen es de pocos % (para una de 40 x 40 texeles seria x1,05). Rebotes: 1 -> 0,652, 2 -> 0,651, 3 -> 0,683 (sol cenital y sin cielo: la pared no recibe luz directa, asi que el 2.o rebote no le llega). El lightmapper no tenia fallo; la comprobacion nueva sigue fallando si los rebotes no se cuentan (3 = 1) o se cuentan de mas (2 > 1).
- **`CramionVoxelTests`**: las huellas de `before` son de 1964cdf (01/11); en `main` el generador cambio despues a proposito y sin interruptor (e5df138, Horizonz 1.0.31: ARBOLES-HZ, CIUDADES, NATURALEZA-HZ y RAMAS-HZ) sin actualizarlas. Entre horizonz-1031 (102bd30) y `main` no cambia nada de `CramionCore/src/voxel` y este bloque no lo toca: las huellas nuevas son las de los mundos de Horizonz de hoy. En los 5 x 5 chunks del sitio del pantano (-1952, 68, 832) no hay charcas (0 columnas, 0 nenufares) y la charca que encuentra la prueba (-1904, 67, 960) tiene 829 columnas de charca y 78 nenufares en sus 3 x 3 chunks: el generador las hace, la prueba miraba donde ya no hay. El terreno lejano ahora compara tambien la altura de la columna, no solo el bloque de arriba.
- **`Coroutine.h`**: nada convierte la promesa por direccion: `startCoroutine` (`Script.h`) pasa `&h.promise()` a `CoPromiseBase*` por tipo y `root` apunta al subobjeto. Solo cambia la disposicion dentro de la DLL de los scripts. rm2-scripts toca otras lineas de este archivo (se fusiona sin conflictos).
- **`cramion_tests_rapidos`** arrastra los shaders SPIR-V que leen `CramionShaderTests` y `CramionMaterialTests` (`cramionfx_deploy`: 228 `.spv` en `ninja -t inputs`): el job de ASan, que solo compila ese objetivo, los tiene.
- **Manual**: `build_manual.py` deja igual las `docs/manual/cpp-*.html` subidas (solo cambian las de componentes, `pruebas.html` y `search.js`, que se regeneran al integrar). El `?v=` de `manual.css` de las 138 paginas subidas (`ab13539204`) es el md5 de la hoja con LF, el mismo que sale ahora con el checkout en CRLF (sin normalizar daria `b9aeda0ec8`). Las paginas de componentes regeneradas no pierden filas: cada fila que sale del diff vuelve con el valor de hoy (y el parrafo del VideoPlayer y el de los arboles, desde `DocGen.cpp`).
- **CI**: YAML parseado (4 jobs, `android` con matriz de 2 ABI). Los comandos del paso del NDK, en local con el `sdkmanager.bat` del SDK local (`--list_installed`, sin bajar nada). `CRAMION_BUNDLE_TOOLCHAIN` solo decide si se baja y se copia llvm-mingw al configurar (no cambia nada de lo que se compila) y ninguna prueba `rapidos` lo usa (las que compilan scripts de C++, `CramionCppScriptTests` y `CramionTemplateTests`, son `lentos`).

Arreglado en la revision:
- **`CramionOptimizationTests`**: si el sistema paraba el hilo en los 12 intentos, cualquier comprobacion que fallara salia "sin comprobar", tambien las que no dependen del tiempo (arbol de zonas, profundidad, llamadas por frame, contadores): en un PC muy cargado (o un runner de la CI) un fallo de verdad del perfilador pasaba sin verse. Ahora van con `timing = false`: cuentan siempre y un fallo en ellas no se toma por una parada del sistema.
- **`CramionNavigationTests`**: el frame de "mover una caja" (limite 16 ms) se media una sola vez y era la prueba rapida que fallaba por la carga (61,7 ms el 06/12). Ahora hasta 3 veces (la caja va y vuelve) con los mejores tiempos, como `bestOfMs`; sin carga basta la primera y los limites no cambian. Las baldosas marcadas cuentan en todas (la peor).
- **`TestTiming.h`**: `std::getenv` avisaba de obsoleta (CRT de Windows) en cada prueba que lo incluye; ahora `_dupenv_s` en Windows, como `JobSystem.cpp` (sin avisos nuevos).
- **CI, job `android`**: `sdkmanager` (cmdline-tools 11 o mas nuevas) necesita Java 17 y el Java por defecto del runner de Windows puede ser el 8, con lo que fallaria al instalar el NDK: el paso usa `JAVA_HOME_17_X64` si esta (si no, el `JAVA_HOME` de siempre).
- **CI, job `asan`**: configura con `-DCRAMION_BUNDLE_TOOLCHAIN=OFF`, como el preset `ci-windows`: sin bajar ni copiar llvm-mingw (~190 MB) en cada pasada; las pruebas rapidas no lo usan (el job de Windows ya las pasa sin el).
- `PRUEBAS.md`: lo de las dos pruebas.

Resultados tras la revision (06/12, con otros bloques de la tanda compilando y pasando pruebas a la vez):
- `ctest --test-dir build-rm -L rapidos -LE gpu -j 2` (Release): **67 de 67** (90 s), sin `CRAMION_TESTS_TIME_SCALE`.
- `ctest --preset rapidos-asan` (`build-asan`, ASan + UBSan): **67 de 67** (665 s).
- `CramionVoxelTests` (`lentos`, Release, `CRAMION_TESTS_TIME_SCALE=4`): 307 de 307 (74 s), con las cuatro que fallaban antes de la tanda. `CramionFeatures21Tests` (Release): 243 de 243.
- Sueltas, despues (Release): `CramionNavigationTests` 44 de 44 (mover una caja: frame 0,91 ms, 2 baldosas, lista en 12 ms) y `CramionOptimizationTests` 45 de 45 (repitio un intento: el sistema paro el hilo 22,7 ms).
- `comprobar-generados.sh sdk build-rm` y `docs build-rm`: al dia. (En `sdk`, `cramion_sdkgen` reescribe `Api.gen.h` y `EntityApi.gen.inc` con LF: en un checkout con `core.autocrlf` `git status` los marca aunque no cambie nada; `git checkout -- CramionCore/sdk` los deja como estaban y lo que dependa de ellos se recompila una vez.)
- Fuzzing: `ctest --preset fuzz` (20 s por objetivo): 5 de 5. Las pasadas de 10 minutos no se han repetido: los ejecutables de `build-fuzz` son del 04/12 (despues de 6435e66) y desde entonces solo han cambiado pruebas, CTest, la CI y documentos.

Sigue abierto (ademas de lo de "Pendiente"):
- **Integracion**: `CramionCore/tools/DocGen.cpp` choca al final de `intros()` con rm2-luz (`ReflectionProbeBox`) y v3-ui (`UIMask` nuevo, `UICanvasGroup`, `UINavigation`, `UIEventTrigger`): quedarse con las dos partes (de v3-ui, su `UIMask`) y regenerar las `componentes*.html`. `cmake/CramionTests.cmake`, `Coroutine.h` y `THIRD_PARTY_NOTICES.md` se fusionan sin conflictos con los bloques que los tocan (ramas de hoy).
- **Las pruebas de otros bloques** (v3-assets, v3-base, v3-editorux, v3-integra, v3-red, v3-seguridad, v3-shadergraph, v3-timeline y v3-transparentes traen archivos de prueba nuevos): las que sean `rapidos` entran solas en `cramion_tests_rapidos` y en el job de ASan; al integrar hay que pasar tambien `ctest --preset rapidos-asan` y, si tienen comprobaciones de tiempo, usar `TestTiming.h`.
- **World Partition con el PC saturado** sigue necesitando `CRAMION_TESTS_TIME_SCALE`: cada tanda son 100 frames seguidos y, con la CPU repartida todo el rato, todas van lentas (repetir no ayuda como en el frame suelto de la navegacion).
- **Densidad de las cartas del lightmap**: el margen para un lado de 1 texel (x2) es una cota, no sale de la cuenta (antes de estirarlo pudo medir menos de medio texel). Con la escena de la prueba (determinista) sobra: la carta de 8 x 1 da 1,34 con un maximo de 2,86. Si xatlas o la escena cambiaran y saliera una carta mas fina, podria fallar sin que el lightmapper este mal.
