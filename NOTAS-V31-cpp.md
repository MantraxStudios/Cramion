# NOTAS v31-cpp (bloque RECARGA RAPIDA DE C++ de la tanda 3.1, 10/12/2026)

Rama `v31-cpp` desde `main` 3.0.2 (bb15735), worktree `D:/Trabajo/NewProyects/Cramion-v31-cpp`.
El trabajo empezo la noche del 10/12 (01:19-01:43, `CppBuild.h/.cpp` sin commit; el PC se reinicio)
y se termino en esta sesion.

Objetivo: cambiar un `.cpp` de Horizonz (54 `.cpp`, 75 000 lineas, 138 `.h`) y tener la DLL
recargada en segundos, no en los 7-9 min de antes.

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Recarga rapida de C++
- **Solo se compila lo que cambio** (`scripting/CppBuild.h`): cada `.cpp` se compila en su propio proceso a un objeto en `Library/CppScripts/obj/<config>/` y se reutiliza mientras no cambie nada de lo que entra en el: el contenido del `.cpp` y de cada cabecera que incluye (el archivo de dependencias del propio compilador: `-MMD -MF` en clang y g++, `/sourceDependencies` en MSVC), los flags, el compilador y su version y el SDK. Una cabecera cambiada recompila solo los `.cpp` que la incluyen (directamente o a traves de otras). Cuenta el contenido, no la fecha: guardar sin cambios no recompila ni recarga (*Sin cambios: sigue la DLL*). Borrar o renombrar un `.cpp` o un `.h` (o copiar uno con fecha vieja) tambien lanza la compilacion (antes no se veia hasta el siguiente cambio). Despues se enlaza la DLL (lld con el clang incluido).
- **En paralelo y sin trabar el editor**: `script.cpp.Jobs` procesos a la vez (0 = los nucleos menos uno, sin pasar de uno por cada 1,5 GB de memoria), con prioridad baja y en un Job Object de Windows (cancelar o cerrar el editor los mata a todos; cada compilador en su propio Job Object anidado, para matar tambien el clang de verdad que lanza el `clang++.exe` de llvm-mingw y medir su CPU y su memoria). Los `.cpp` que mas tardaron la vez anterior empiezan antes.
- **Nada viejo se cuela en la DLL**: la lista del enlace sale de las fuentes de ahora (un `.cpp` borrado sale de la DLL y su objeto se borra); un objeto solo vale con su registro, que se escribe cuando el compilador termino bien y el objeto ya esta en su sitio (se compila a un temporal y se renombra), con su tamano y fecha; si un archivo cambia mientras se compila, ese objeto se recompila la vez siguiente; cada juego de flags tiene su carpeta (se guardan las tres ultimas). La DLL se enlaza a un temporal y se mueve a su sitio.
- **Cabecera precompilada**: `cramion/Script.h` se precompila una vez por juego de flags (clang, `-include-pch`) y la usan los `.cpp` cuya primera directiva lleva a ella (directamente o por su propia cabecera, como la plantilla de un script nuevo). `script.cpp.PrecompiledHeader` la apaga. Con MSVC y g++ no hay PCH (ver *Pendiente*).
- **Cancelar compilacion** en la barra del editor de codigo: los procesos del compilador mueren y sigue la DLL anterior. El estado dice por donde va (*Compilando (12/55 archivos)*, *enlazando*) y, al terminar, cuantos se compilaron y cuantos salieron de la cache. El tiempo maximo de la compilacion (30 min) sigue igual.
- **El editor compila con `-O1` y la depuracion solo de lineas** (`script.cpp.EditorOptimization`: 0, 1 o 2; con 1 y 2, `-gline-tables-only`: pila y puntos de ruptura, sin variables): en Horizonz, un 30% menos de CPU y casi la mitad de memoria que `-O2 -g` (con clang, `-O1` casi no compila mas rapido que `-O2`; lo que pesa es la depuracion completa). **El juego exportado siempre con `-O2`** y la depuracion completa, en su carpeta (`Library/CppScripts/export`, con su cache) y sin tocar la DLL del editor. `script.cpp.Optimize = false` sigue siendo `-O0` en el editor. Cambiar el nivel (o el modo Depurar) vuelve a compilar solo.
- **Modo Depurar** (`script.cpp.Debug`, en *Configuracion del motor > Compilacion* y en la ventana de depurar): `-O0 -g`. **Sin tiempo maximo con un depurador conectado**: mientras haya un depurador en el proceso de los scripts (o en el propio editor), una llamada no se corta por `script.cpp.TimeoutMs` (solo se mira al pasarse del tiempo: sin depurador no cuesta nada). En Linux, con el modo Depurar el proceso de los scripts deja que se le conecte un depurador aunque Yama solo lo permita al padre.
- **Adjuntar depurador** (barra del editor de codigo y *Configuracion del motor*, en Play): escribe `.vscode/launch.json` en la carpeta del proyecto con el PID del proceso de los scripts y la carpeta de los simbolos (`.pdb`): una configuracion de CodeLLDB (`lldb`, attach por PID), una de Visual Studio (`cppvsdbg`, `processId`, `symbolSearchPath`) y otra que pregunta el proceso (`${command:pickMyProcess}`). Las configuraciones del usuario se conservan (se lee con comentarios); un `launch.json` que no se puede leer se guarda antes como `launch.json.bak`. Una ventana explica como usarlo en VS Code y en Visual Studio, con el PID, si hay un depurador conectado y el modo Depurar.
- **Inspector en vivo**: en Play, el Inspector del *C++ Script* del objeto seleccionado ensena sus `Property<T>` tal como estan en el script ahora, unas veces por segundo (`script.cpp.LiveInspectorHz`, 5; 0 lo apaga), y lo que se cambie ahi le llega al script en marcha al momento. Solo se lee el objeto seleccionado (sin seleccion no cuesta nada) y leer no llama a nada del script. Va por un mensaje nuevo del proceso de los scripts (`Op::Properties`) y una exportacion nueva de la DLL (`cramion_properties`); las DLL de un SDK anterior no la tienen y el Inspector ensena lo de siempre.
- **MCP**: `cpp_compile` y `cpp_compile_status` devuelven tambien `compiled`, `reused`, `unchanged`, `cancelled` y `optimization`; sin cambios no se recargan los scripts.
- `cramion_cppbuild_bench`: mide la compilacion de un proyecto (frio, sin cambios, tocar, un `.cpp`, una cabecera) por nivel `-O`, y la de antes (`--antes`).
- Linux: un clang elegido a mano (`script.cpp.Compiler` o `CRAMION_CXX`) ya no se toma por g++ ("clang++" contiene "g++"); con g++ no hay cabecera precompilada.
- **Medido en Horizonz** (copia: 54 `.cpp` + `ScriptMain.cpp`, clang incluido, 5 procesos, con el PC compartido con otras compilaciones): cambiar un `.cpp` pasa de recompilarlo todo (950 s; 12 min de CPU) a **13 s** con el nivel del editor (7 s con `-O0`); guardar sin cambios, 0,2 s; cambiar una cabecera que incluyen 29 `.cpp`, 99 s (65 s con `-O0`). La DLL exporta los mismos simbolos que antes.

### Cambios a tener en cuenta
- **El editor compila con `-O1` y la depuracion solo de lineas**: los scripts corren algo mas lentos en el Play del editor que en el juego exportado (`-O2`), y un depurador conectado sin el modo Depurar ve la pila y las lineas pero no las variables (antes, con `-O2 -g`, algunas). `script.cpp.EditorOptimization = 2` compila como el juego (la depuracion sigue siendo de lineas); el modo Depurar, con todas las variables.
- **Exportar compila los scripts aparte** (`-O2`): la primera exportacion tras pasar a la 3.1 compila todo una vez (despues solo lo que cambio).
- **`Library/CppScripts/obj`** guarda los objetos (de 1 a 3 juegos de flags; en Horizonz, 119 MB con el nivel del editor, 244 MB con `-O2 -g` y 363 MB con `-O0 -g`). Se puede borrar sin perder nada (se recompila).
- **`Library/CppScripts/build.json`** guarda la DLL de la ultima compilacion del editor, su nivel, cuando empezo y que archivos vio: al abrir el proyecto se carga esa DLL (no la mas nueva de la carpeta), y una de otro nivel, un `.cpp` guardado mientras compilaba o un archivo borrado con el editor cerrado la vuelven a compilar. Sin `build.json` (proyectos de antes), como siempre.
- **C++ del motor**: `CppCompileResult` gana `compiled`, `reused`, `jobs`, `optimization`, `config`, `unchanged` y `cancelled`; `CppScriptSystem` gana `cancelCompile`, `compileProgress`, `editorOptimization`, `compileForExport`, `scriptProcessId`, `debuggerAttached`, `liveValues` y `setLiveValues`.

## Archivos tocados

Nuevos:
- `CramionCore/include/CramionCore/scripting/CppBuild.h`, `CramionCore/src/scripting/CppBuild.cpp`: el motor de compilacion incremental (tareas, cache, PCH, procesos en paralelo con Job Object o grupo de procesos, enlace, limpieza).
- `CramionCore/tools/CppBuildBench.cpp`: `cramion_cppbuild_bench`.
- `docs-src/pages/depurar-cpp.html`: pagina nueva del manual (registrada en `docs-src/pages.json` tras *Recarga en caliente*).

Modificados (bloques localizados):
- `CramionCore/src/scripting/CppScripts.cpp`: compila con `CppBuild` (`buildScripts`; el editor optimizado con la depuracion de lineas), CVars nuevas, cancelar y progreso, `compileForExport`, `build.json` con el nivel, `upToDate` mira el nivel, la hora de inicio de la ultima compilacion comprobada y si falta o sobra algun archivo, sin tiempo maximo con depurador (`debuggerAttached`, `engineDebugged`), `--depurable` al lanzar el proceso, Inspector en vivo (`Op::Properties`, cache por entidad), errores del enlazador, `cppLiveValueToInspector`, `cppChangedValues`, `cppDebugLaunchJson`, `writeCppDebugLaunch`; `newestSourceTime` cuenta tambien que archivos hay (borrar o renombrar uno es un cambio para el editor); `findCompiler` en POSIX ya no toma un clang elegido a mano por g++ (fallo de antes: "clang++" contiene "g++", y con g++ no hay PCH). La compilacion de antes (un proceso) sigue con `script.cpp.Incremental = false`.
- `CramionCore/include/CramionCore/scripting/CppScripts.h`: lo nuevo de `CppCompileResult` y `CppScriptSystem` y las funciones libres.
- `CramionCore/include/CramionCore/scripting/CppScriptIpc.h`: `Op::Properties = 12`.
- `CramionCore/sdk/cramion/ScriptMain.cpp`: `cramion_properties` (exportacion opcional; el ABI no cambia).
- `CramionEditor/host/ScriptHost.cpp`: `Op::Properties` (y `Missing` si la DLL no la tiene); en Linux, `--depurable` -> `prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY)`.
- `CramionEditor/src/EditorApp.h`: estado de la ventana de depurar y del Inspector en vivo (al final de la clase).
- `CramionEditor/src/EditorCppScripts.cpp`: progreso, cancelar, *Sin cambios*, cambio de nivel, Inspector en vivo, *Adjuntar depurador* y su ventana, seccion *Compilacion (recarga rapida)* en *Configuracion del motor*.
- `CramionEditor/src/EditorExport.cpp`: Windows y Linux compilan con `compileForExport` (`-O2`) en vez de copiar la DLL del editor.
- `CramionEditor/src/EditorMcp.cpp`: `cpp_compile` / `cpp_compile_status` devuelven `compiled`, `reused`, `unchanged`, `cancelled` y `optimization`; sin cambios no se recarga.
- `CramionCore/CMakeLists.txt`: objetivo `cramion_cppbuild_bench`.
- `CramionCore/tests/CppScriptTests.cpp`: pruebas nuevas (abajo).
- `docs-src/pages/recarga.html` (seccion *Solo se compila lo que cambio*), `scripts-cpp.html` (CVars), `exportar.html` (la DLL `-O2` del juego), `pages.json`.

## CVars nuevas

| CVar | Defecto | Que |
|---|---|---|
| `script.cpp.EditorOptimization` | 1 | Nivel `-O` del editor (0, 1, 2; con 1 y 2, depuracion solo de lineas). Exportar siempre `-O2 -g` |
| `script.cpp.Debug` | false | Modo Depurar: `-O0 -g`; en Linux, deja conectar un depurador |
| `script.cpp.Jobs` | 0 | Procesos del compilador a la vez (0 = nucleos - 1, limitado por memoria) |
| `script.cpp.Incremental` | true | false: todo en un proceso y sin cache, como antes |
| `script.cpp.PrecompiledHeader` | true | Precompilar `cramion/Script.h` (clang) |
| `script.cpp.LiveInspectorHz` | 5 | Lecturas por segundo del Inspector en vivo (0 = apagado) |

Todas `Saved`. `script.cpp.Optimize` cambia de significado: ahora es "optimizar en el editor" (false = `-O0`); ya no afecta al juego exportado.

## API nueva
- C++ del motor: `cppbuild::build`, `Request` (con `line_tables_only`), `Result`, `Progress`, `FileReport`, `defaultJobs`, `configName`, `parseDepfile`, `parseMsvcDependencies`, `startsWithSdkHeader`; en `CppScriptSystem`: `cancelCompile()`, `compileProgress()`, `editorOptimization()`, `compileForExport(carpeta)`, `scriptProcessId()`, `debuggerAttached()`, `liveValues(entidad)`, `setLiveValues(entidad, valores)`; libres: `cppLiveValueToInspector`, `cppChangedValues`, `CppDebugTarget`, `cppDebugLaunchJson`, `writeCppDebugLaunch`.
- Protocolo del proceso de los scripts: `Op::Properties` (u32 id, str JSON de lo que se cambia -> str JSON con todos los `Property<T>`). Un proceso o una DLL anteriores contestan `Missing`.
- DLL de los scripts: exportacion opcional `cramion_properties(instancia, set_json, out, size, error, error_size)`. Sin API nueva para los scripts (no hace falta regenerar `Api.gen.h`).

## Medidas

Horizonz (copia en el scratchpad de la sesion: 54 `.cpp` + `ScriptMain.cpp` de su SDK, 75 000 lineas, 138 `.h`), `cramion_cppbuild_bench` con el clang incluido (llvm-mingw, clang 23.1.2), `--jobs 5` y prioridad baja, en el PC de 16 hilos y 32 GB **compartido con otras dos compilaciones de la tanda**: los tiempos de reloj estan inflados y tienen ruido; la CPU (entre parentesis) es la cifra estable. El "antes" es la compilacion de la 3.0.2 (la que queda con `script.cpp.Incremental = false`: todo en un proceso, `-O2 -g`; el encargo decia 7-9 min con el PC libre).

| Escenario (segundos de reloj; CPU) | Antes | `-O0 -g` | `-O1 -g` | **`-O1 -gl` (editor)** | `-O2 -g` (exportar) |
|---|---|---|---|---|---|
| En frio (55 archivos) | 949,7 (738) | 96,5 (285) | 257,5 (661) | **167,6 (487)** | 621,5 (709) |
| Sin cambios | todo otra vez (*) | 0,2 | 0,2 | **0,2** | 0,3 |
| Tocar (fecha nueva, mismo contenido) | todo otra vez | 0,2 | 0,3 | **0,2** | 0,2 |
| Un `.cpp` (`Crafteo.cpp`, 796 lineas) | todo otra vez | 7,2 (7,2) | 23,4 (17,8) | **13,1 (12,0)** | 22,3 (16,4) |
| Una cabecera (`Inventario.h`: 29 `.cpp`) | todo otra vez | 64,7 (207) | 168,8 (504) | **99,4 (373)** | 339,6 (538) |
| Memoria maxima de un proceso | 1116 MB | 483 MB | 1103 MB | **623 MB** | 1094 MB |

(*) Antes, F7 o guardar (aunque no cambiara nada) recompilaba todo. Con `-O2` en frio el PC estaba mas cargado que con los otros niveles (709 s de CPU en 621 s de reloj con 5 procesos).

CPU de un archivo (el `cc1` de clang, con la PCH; `-gl` = `-gline-tables-only`):

| Archivo | `-O0` | `-O0 -g` | `-O1` | `-O1 -gl` | `-O1 -g` | `-O2` | `-O2 -gl` | `-O2 -g` |
|---|---|---|---|---|---|---|---|---|
| `Crafteo.cpp` | 3,8 s | 4,8 s | 9,3 s | 10,2 s | 14,7 s | 10,9 s | 11,0 s | 15,5 s |
| `Red.cpp` (1596 lineas, el que mas tarda) | 12,3 s | 15,2 s | 29,6 s | 33,6 s | 45,4 s | 34,2 s | 36,9 s | 50,9 s |
| `Red.cpp`, memoria | 433 MB | 522 MB | 448 MB | 659 MB | 1132 MB | 447 MB | 663 MB | 1134 MB |

- **Por que `-O1 -gl` en el editor**: con clang, `-O1` compila casi como `-O2` (5-10% menos); la depuracion completa es ~30% de la CPU con optimizacion y dobla la memoria. `-O1 -gl` frente a `-O2 -g`: -31% de CPU en frio y en la cabecera, -27% en un `.cpp`, -43% de memoria. `-O0 -g` compila ~1,7 veces mas rapido que `-O1 -gl`, pero los scripts corren mas lentos (no se midio en Play: este bloque no tiene pruebas con GPU); queda como opcion (`script.cpp.EditorOptimization = 0`).
- **PCH** (mismo bench con `--sin-pch`, `-O0`): en frio 318 s de CPU sin ella y 285 s con ella (-10%), la cabecera 243 / 207 s (-15%), `Crafteo.cpp` 6,3 / 5,2 s compilando. Ganancia modesta: en Horizonz pesan mas sus propias cabeceras que `cramion/Script.h`. Compensa con clang (la PCH se hace una vez, en paralelo con los `.cpp` que no la usan); con MSVC y g++ no hay (ver *Pendiente*).
- **Las mismas exportaciones**: `llvm-readobj --coff-exports` da los mismos 13 nombres en la DLL de antes y en las nuevas (`-O0`, `-O1`, `-O1 -gl`, `-O2`); la de `-O2` mide lo mismo que la de antes (16 995 328 bytes). (El bench usa el SDK de Horizonz, sin `cramion_properties`; con el de la 3.1 sale una mas, la del Inspector en vivo.)
- **Objetos en disco** por juego de flags: 119 MB con `-O1 -gl`, 244 MB con `-O2 -g`, 363 MB con `-O0 -g` (con la PCH, 19 MB).
- **Con el PC libre** y los procesos por defecto (15 en 16 hilos) el frio deberia bajar mucho (la CPU se reparte entre 15 y manda el archivo mas largo, `Red.cpp`, ~35 s): no se pudo medir, el PC estaba ocupado por la tanda.

## Pruebas y resultado (Release, clang, build-rm)

- `CramionCppScriptTests --compilacion` (nuevo: solo la recarga rapida, sin el resto de la suite): **56 comprobaciones, 0 fallos**. Piezas sin compilador (archivo `.d` con lineas partidas, espacios y `$$`; JSON de `/sourceDependencies`; que `.cpp` usan la PCH: directo, por una cadena de cabeceras propias con guardas y `#pragma once`, no con un `#define` u otra cabecera antes; `defaultJobs`; Inspector en vivo: `{"$e"}` -> `{"$uuid"}`, entidad borrada -> null, assets sin ruta, listas; `cppChangedValues`; `launch.json`: conserva las del usuario con comentarios, rehace las de Cramion, PID y simbolos, uno roto se avisa y se guarda como `.bak`). Compilacion de verdad con el clang incluido: en frio (4 objetos, PCH creada y usada por A y B, no por C que empieza por `<cstdint>`), sin cambios (todo de la cache, misma DLL, 0,2 s), otra fecha con el mismo contenido (nada), un `.cpp` cambiado (solo ese; la DLL anterior se borra), una cabecera cambiada (solo el `.cpp` que la incluye), un objeto a medias (se recompila), un `.cpp` borrado (fuera del enlace y sin su objeto), otro nivel `-O` (otra carpeta; al volver, su cache), solo lineas de depuracion (otra carpeta, `-gl`), errores en dos archivos (los dos con `archivo:linea`; arreglado uno, el otro sigue), cancelar a mitad (se corta en 0,06 s, sin temporales, la siguiente termina lo que faltaba), tiempo maximo de 1 s (se corta), `script.cpp.Incremental = false` (como antes). Con `CppScriptSystem`: nivel del editor y modo Depurar, compilar con la cache (el editor con `-O1 -gl`), *sin cambios* sin describir ni recargar, `upToDate` (fecha, archivo borrado aunque tenga fecha vieja, otro nivel), la firma de "algo cambio" del editor con un archivo borrado o renombrado, exportar a `-O2` con la depuracion completa en `export/` sin tocar la DLL del editor, `build.json`, `cancelCompile`.
- `CramionCppScriptTests` completo: **184 comprobaciones, 0 fallos** (antes de la 3.1: 115 `check` en el archivo, ahora 183). Los fallos a proposito de la suite (scripts que rompen) salen con su pila y `archivo:linea` tambien con la depuracion solo de lineas. Incluye, en Play con el proceso de verdad, el Inspector en vivo: los 7 `Property<T>` del script con sus valores de ahora (numero, enum, lista, entidad como `{"$uuid"}`, asset vacio null, color), cambiar `extra` a 2,5 y que el script lo use en el frame siguiente (10 + 2,5), `null` = su valor por defecto, `script.cpp.LiveInspectorHz = 0` no lee, el PID del proceso y fuera de Play nada. La suite compila sus scripts con la cache y `-O1`.
- **Otros compiladores** (`cramion_cppbuild_bench --compilador`, proyecto minimo de 3 `.cpp` + `Comun.h`, `-O1`, 3 procesos): **MSVC** con `vcvars64.bat` (Build Tools 2022, 14.44): en frio 16,6 s (4 objetos, sin PCH), sin cambios y tocar 0,0 s, un `.cpp` 4,8 s (1), una cabecera 4,8 s (sus 2 `.cpp`, por `/sourceDependencies`), la DLL enlazada con `link.exe`. **clang del sistema** (clang 23.1.4, destino MSVC): en frio 7,4 s (PCH creada), un `.cpp` 1,8 s (PCH usada), una cabecera 4,3 s.
- **Linux/Android**: el codigo POSIX (`CppBuild.cpp`, `CppScripts.cpp`, `ScriptHost.cpp`) compila sin avisos con el clang del NDK 30 (`--target=aarch64-linux-android26/29` y `armv7a`, `-fsyntax-only -Wall -Wextra`). No se ejecuto en Linux.
- `CramionEditor` (y `CramionPlayer`, `CramionScriptHost`, `CramionMcp`) compila y enlaza en `build-rm`; los avisos que salen son de antes (`EditorGameplay.cpp`, `localtime`/`getenv` de `EditorMcp.cpp`).
- `CramionTemplateTests` (lentos: crea cada plantilla, compila sus scripts de C++ con `CppScriptSystem`, ahora por `CppBuild` con `-O1 -gl`, y la juega sin GPU): **146 comprobaciones, 0 fallos**; 13 compilaciones de plantillas, de 5,7 a 8,1 s cada una (y una de 0,0 s: la segunda apertura de la misma escena, de la cache).
- `CramionPackageCodeTests` (el codigo de un paquete sin permiso no se compila: la lista de fuentes que usa `CppBuild`): **TODO OK**.
- `cramion_cppbuild_bench` sobre Horizonz (arriba, *Medidas*): todas las compilaciones bien, con el mismo conjunto de exportaciones.

## Pendiente y por que
- **PCH con MSVC (`/Yc` `/Yu`) y g++ (`.gch`)**: no se hizo. Con MSVC la PCH obliga a que cada `.cpp` empiece por el mismo `#include` (o `/FI`) y a compilar con los mismos flags que el `.pch`, con su `.obj` en el enlace; con g++ el `.gch` solo vale si se encuentra antes que la cabecera en las rutas de inclusion. El editor trae su clang y es lo que se usa (y lo que se midio); con MSVC y g++ funciona todo lo demas (cache por archivo, en paralelo, cancelar), solo sin PCH.
- **Linux**: el codigo POSIX de `CppBuild` (posix_spawn, grupo de procesos, `waitpid`, `/proc/self/status`) compila (comprobado con el clang del NDK para aarch64), pero no se ha ejecutado en un Linux de verdad.
- **Avisos del compilador**: como antes, la Consola C++ lista los errores; los avisos van en el registro de la compilacion.
- **Exportar bloquea el hilo principal mientras compila** (como antes): la primera exportacion tras la 3.1 compila todo a `-O2`.
- **Cuanto corren los scripts con cada nivel en el Play de Horizonz**: no se midio (necesita GPU y este bloque no tiene pruebas con GPU). Es lo que falta para decidir si `-O0` vale como nivel por defecto del editor (compila ~1,7 veces mas rapido que `-O1 -gl`).
- **Medidas con el PC libre**: todas se tomaron con otras dos compilaciones de la tanda en marcha (5 procesos nuestros a prioridad baja); con el PC libre y los 15 procesos por defecto el frio y la cabecera bajan bastante mas.
- **Idea no hecha**: compilar a `-O0` solo el `.cpp` recien cambiado (recarga aun mas rapida) y volver a su nivel despues, en segundo plano. Mezcla objetos de dos niveles en una DLL; no compensaba el riesgo al final del bloque.

## Riesgos
- **Cache con algo viejo**: la clave de cada objeto se probo con cabeceras cambiadas, borradas, flags distintos, objetos a medias y compilaciones cortadas; una cabecera que el compilador no lista (p. ej. un `#include` con macro que cambia de archivo sin que cambie ninguno de los listados) seria el caso raro. Remedio: borrar `Library/CppScripts/obj` o `script.cpp.Incremental = false`.
- **PCH**: solo para los `.cpp` cuya primera directiva lleva a `cramion/Script.h`; si un `#define` antes cambiase el SDK, ese `.cpp` no usa la PCH. Un fallo por la PCH (p. ej. el `.pch` borrado a mano) reintenta ese archivo sin ella y lo dice en el registro (en el frio de `-O2` del bench, con el PC muy cargado, `Inventario.cpp` acabo compilado sin ella, que solo pasa por ese reintento; el motivo no quedo guardado: el aviso en el registro se anadio despues).
- **Memoria**: con `-O2 -g` (exportar), los `.cpp` grandes de Horizonz llegan a 1,1 GB por proceso (`Red.cpp`; 620 MB con el nivel del editor, 480 MB con `-O0`); `script.cpp.Jobs` por defecto se limita a uno por cada 1,5 GB.
- **`-O1` en el editor**: un fallo que solo salga con `-O2` (comportamiento indefinido) se veria en el juego exportado y no en el editor. `script.cpp.EditorOptimization = 2` para probar como el juego.
- **Inspector en vivo**: el componente cambia sus valores solo mientras se dibuja el Inspector (en Play no hay deshacer y al parar se restaura el mundo). Lo editado en vivo tambien queda en el componente durante el Play (si el proceso se reinicia, el script lo conserva).
- **Sin tiempo maximo con depurador en el editor**: si el propio editor esta en un depurador, un bucle infinito de un script no se corta (se puede pausar desde el depurador).

## Probar a mano (GPU, editor, Android)
1. Abrir Horizonz (copia), F7: la primera vez compila todo (*Compilando (n/55 archivos)*); cambiar un `.cpp` y guardar en Play: se recarga en segundos; guardar sin cambios: *Sin cambios*.
2. Cambiar `Inventario.h` y guardar: solo los `.cpp` que la incluyen.
3. *Cancelar compilacion* a mitad: sigue la DLL anterior y la siguiente compilacion termina bien.
4. *Configuracion del motor > Compilacion*: cambiar el nivel y el modo Depurar (se vuelve a compilar solo); el texto *Nivel ahora*.
5. Play, seleccionar un objeto con un script de C++: el Inspector dice *En vivo* y los valores cambian si el script los cambia; arrastrar un valor y ver que el script lo usa; con varios seleccionados, sin *En vivo*.
6. *Adjuntar depurador*: `.vscode/launch.json` con el PID; en VS Code con CodeLLDB, F5 en *Cramion: scripts de C++ (lldb, ...)*, un punto de ruptura en `update()`: el juego espera sin cortarse (sin *tardo mas de 2000 ms*); al desconectar, sigue. Sin el modo Depurar se ve la pila y las lineas pero no las variables; con el modo Depurar, las variables.
7. Visual Studio: *Asociar al proceso* `CramionScriptHost.exe`, punto de ruptura con los `.pdb`.
8. Exportar Windows: el registro dice *Compilando los scripts para el juego exportado (-O2)* y el juego corre; la DLL del editor sigue cargada.
9. Android: sin cambios en su camino (`AndroidBuild.cpp` compila con el NDK a `-O2` como antes); exportar un APK con scripts y probarlo.
10. Linux: compilar el editor y repetir 1-3 y 6 con gdb/lldb.

## Revision (revisor independiente, 10/12 noche)

Revisado todo `git diff bb15735..v31-cpp` (el `main` local es el dd0e5ca viejo: la base de verdad es bb15735, la 3.0.2), 20 archivos y ~4000 lineas, buscando sobre todo que algo viejo se cuele en la DLL. Arreglos en 5f330d5, 86a6614 y el commit que cierra esta seccion. Archivos que toca la revision: `CppScripts.cpp`, `CppScripts.h` (un comentario), `CppBuild.cpp`, `CppScriptTests.cpp`, `CramionEditor/server/ServerMain.cpp` y estas notas.

### Arreglado
1. **Al abrir el proyecto se podia cargar una DLL que no era la de la ultima compilacion.** `setBuildFolder` cogia la `.dll` mas nueva de la carpeta, pero con la cache del enlace, volver de otro nivel (`-O1` -> modo Depurar -> `-O1`) reutiliza la DLL de `-O1` de antes sin enlazar, y la mas nueva sigue siendo la de `-O0`. Al reabrir el proyecto (y tras `cpp_compile` sincrono del MCP, que llama a `setBuildFolder` despues de compilar) se cargaba la de `-O0`; como `build.json` nombraba otra, su nivel quedaba sin saber y `upToDate` la daba por buena (el Play del editor a `-O0` sin decirlo). Ahora manda la DLL de `build.json` si sigue ahi (sin `build.json`, la mas nueva, como antes). Ademas `build.json` se lee sin `json::value()`, que lanza con un tipo distinto: un `build.json` tocado a mano tiraba la apertura del proyecto.
2. **En otra sesion, `upToDate` solo miraba la fecha de la DLL**: la hora de inicio y la lista de archivos de la ultima compilacion solo estaban en memoria, asi que un `.cpp` guardado mientras compilaba (anterior a la DLL, posterior al inicio) o un `.cpp`/`.h` borrado con el editor cerrado no se veian al reabrir hasta el siguiente cambio (en la misma sesion si). `build.json` guarda ahora `started` (cuando empezo la compilacion) y `files` (firma de la lista de `.cpp` y `.h`, con las rutas relativas a Assets: mover el proyecto no la cambia) y `setBuildFolder` los recupera. Compatible: sin esos campos, como antes.
3. **`upToDate` miraba una lista fija del SDK**, sin `EntityApi.gen.inc` ni `Test.h` (de antes de la 3.1; la clave de los objetos ya miraba todo `cramion/`): ahora mira toda la carpeta.
4. **MSVC: otro SDK de Windows no invalidaba los objetos.** Las cabeceras de `INCLUDE` (SDK de Windows, STL) se quitan de las dependencias de `/sourceDependencies` y sus carpetas no entraban en la identidad del compilador; ahora si (llevan la version en la ruta).
5. **Servidor dedicado de Linux** (`ServerMain.cpp`): llamaba a `compile()`, que en la 3.1 compila con el nivel del editor (`-O1 -gline-tables-only`): el servidor habria corrido los scripts menos optimizados que con la 3.0.2 (`-O2 -g`). Ahora `compileForExport(carpeta)`, como el juego exportado. Es la rama POSIX: comprobada con el clang del NDK 30 (`-fsyntax-only`, aarch64), no ejecutada en Linux.
6. **Inspector en vivo**: un `Missing` por "no existe la instancia" (objeto recien creado o destruido) ponia `live_unsupported` y apagaba el Inspector en vivo de todos los objetos hasta otra DLL; ahora solo lo apaga una DLL sin `cramion_properties`. Y una lectura que falla ya no se repite cada frame (espera al siguiente turno de `LiveInspectorHz`).
7. **Registros (`.rec`, `link.rec`) con otros tipos**, tocados a mano: `json::value()` lanzaba y la compilacion fallaba hasta borrar `obj/`; ahora ese registro no vale y el objeto se recompila.
8. El comentario de `newestSourceTime` en `CppScripts.h` (ya no es una fecha sino una firma).

### Revisado y correcto (sin cambios)
- La clave de cada objeto: el contenido del `.cpp` y de cada cabecera del `.d` (tambien las del SDK que llegan por la PCH: comprobado que `-MMD` con `-include-pch` las lista), los flags, el compilador (ruta, tamano, fecha y `--version`), todo el SDK y las cabeceras de Assets con el mismo nombre que una dependencia (una nueva que la tape). Probado (prueba nueva): include con `../`, cabecera nueva con el mismo nombre mas cerca, cabecera borrada (error, no el objeto viejo), SDK cambiado (todo y la PCH), `.cpp` guardado mientras se compila.
- Objeto a medias: se compila a `tmp/` y se renombra; el registro se borra antes de compilar y se escribe despues, y no si algo cambio durante la compilacion. Cancelar y el tiempo maximo matan el arbol de procesos y limpian `tmp/`. Nombres `<nombre>-<hash de la ruta>` (dos `Foo.cpp` en carpetas distintas no chocan; renombrar solo mayusculas en Windows tambien va bien); cada tarea con su `.d` y su temporal; la PCH va la primera de la cola y los que la usan la esperan.
- Errores: la salida de cada proceso se guarda aparte y se junta por archivo (no se mezcla); los de varios archivos salen todos con `archivo:linea`.
- Exportar: `-O2 -g` completo, en su carpeta, sin cancelar; el enlace con el mismo orden y flags que la 3.0.2 (abajo: el mismo codigo maquina).
- Modo Depurar: sin depurador conectado el tiempo maximo sigue (`debuggerAttached`/`engineDebugged` solo se miran al pasarse del tiempo).
- Inspector en vivo: sin objeto seleccionado no hace nada; con uno, como mucho `LiveInspectorHz` (5) viajes por segundo, con el limite de 4 MB del bloque de datos (como el snapshot).

### Medidas propias
Horizonz (la copia de `v31-tanda/bench-cpp`: 54 `.cpp` + `ScriptMain.cpp`, su SDK), `cramion_cppbuild_bench` con el clang incluido (23.1.2), `--jobs 5`, prioridad baja, el PC compartido con la tanda. Segundos de reloj (CPU):

| Escenario | Antes (1 proceso, `-O2 -g`) | `-O0 -g` | **`-O1 -gl` (editor)** | `-O2 -g` (exportar) |
|---|---|---|---|---|
| En frio (55) | 744,6 (689,7) | 66,0 (266,2) | **130,3 (481,4)** | 175,0 (664,2) |
| Sin cambios | todo otra vez | 0,2 | **0,2** | 0,2 |
| Tocar | todo otra vez | 0,1 | **0,1** | 0,2 |
| Un `.cpp` (`Crafteo.cpp`) | todo otra vez | 6,4 (6,8) | **10,6 (10,5)** | 15,8 (15,6) |
| Una cabecera (`Inventario.h`, 29 `.cpp`) | todo otra vez | 48,4 (204,0) | **99,1 (377,8)** | 129,7 (521,6) |
| Memoria maxima de un proceso | 1116 MB | 482 MB | **622 MB** | 1094 MB |

Cuadran con las del bloque (la CPU dentro de un 5-10%; el reloj algo mejor: el PC iba menos cargado).

PuertoEsmeralda (copia de solo sus `.cpp` y `.h` de `v31-tanda`: 8 `.cpp`, 33 `.h`, 29 500 lineas; con el SDK de la 3.1, `--fuente Scripts/HUD.cpp --cabecera Scripts/MapaDatos.h`):

| Escenario | Antes (1 proceso, `-O2 -g`) | **`-O1 -gl` (editor)** | `-O2 -g` (exportar) |
|---|---|---|---|
| En frio (9) | 94,1 (90,6) | **21,4 (58,7)** | 28,4 (80,7) |
| Sin cambios / tocar | todo otra vez | **0,0** | 0,0 |
| Un `.cpp` (`HUD.cpp`, el mas largo) | todo otra vez | **10,2 (9,9)** | 15,4 (15,0) |
| Una cabecera (`MapaDatos.h`, los 8 `.cpp`) | todo otra vez | **13,3 (50,2)** | 18,1 (71,2) |
| Memoria maxima | 340 MB | **182 MB** | 318 MB |

- **La misma DLL que antes, instruccion a instruccion**: en los dos proyectos, la DLL de `-O2 -g` incremental y la de antes (`--antes`, la compilacion de la 3.0.2) miden lo mismo (Horizonz 16 995 328 bytes, PuertoEsmeralda 3 595 776), tienen las mismas exportaciones (13 con el SDK de Horizonz, 16 con el de la 3.1) y las mismas DLL importadas (14 y 13), y su desensamblado es identico (`llvm-objdump -d` quitando direcciones: 2 170 914 y 507 960 lineas). Solo cambia `.rdata` en Horizonz, en 40 bytes: las rutas de los `.cpp`, que en el bench estan en otra carpeta. Las de `-O0` y `-O1 -gl`, las mismas exportaciones.
- Frente a la DLL que tenia PuertoEsmeralda (3.0.2, SDK de entonces), la de la 3.1 exporta una mas: `cramion_properties` (Inspector en vivo, opcional).

### Pruebas tras la revision
- `CramionCppScriptTests --compilacion`: **75 comprobaciones, 0 fallos** (19 nuevas en `testCppBuildRevision`: include con `../`, cabecera tapada por otra con el mismo nombre, cabecera borrada y vuelta a poner, SDK cambiado, registro con otros tipos, `.cpp` guardado mientras se compila (se vio el compilador en marcha), renombrar solo mayusculas, modo Depurar y vuelta a `-O1` con la DLL de antes, reabrir el proyecto con esa DLL, guardado mientras compilaba en otra sesion, `.h` borrado con el editor cerrado, `build.json` con otros tipos).
- `CramionCppScriptTests` completo: **203 comprobaciones, 0 fallos** (antes 184).
- `CramionTemplateTests`: **146 comprobaciones, 0 fallos** (13 compilaciones de plantillas, de 5,7 a 8,5 s, y una de la cache en 0,0 s).
- `CramionPackageCodeTests`: **TODO OK**.
- Compilan en `build-rm` (clang): `CramionCppScriptTests`, `CramionTemplateTests`, `CramionPackageCodeTests`, `cramion_cppbuild_bench`; los avisos que salen son de antes (`getenv`, `Scripting.cpp`). `CramionEditor` no se recompilo: la revision no toca su codigo (`CppScripts.h` solo cambia un comentario). Rama POSIX con el clang del NDK 30: `CppScripts.cpp` y `CppBuild.cpp` sin avisos (`-fsyntax-only -Wall -Wextra`, aarch64 y armv7a), `ServerMain.cpp` sin errores (aarch64).

### Lo que queda (riesgos)
- Una cabecera nueva en Assets que tape una del sistema (`Assets/time.h` frente a `<time.h>`, por `-I Assets`) no recompila nada: las del sistema no estan en el `.d` (`-MMD`). Remedio: borrar `Library/CppScripts/obj`.
- Las cabeceras de llvm-mingw y libc++ tampoco estan en el `.d`: un toolchain cambiado sin que cambien `clang++.exe` (tamano y fecha) ni su `--version` no se notaria. El toolchain va con el editor y cambia de version con el: improbable.
- El `.vscode/launch.json` del usuario pierde sus comentarios al reescribirse (se quitan al leerlo); uno con comas finales no se puede leer y se guarda como `.bak` antes (lo dice la ventana).
- `cpp_compile` sincrono del MCP llama a `setBuildFolder` sin esperar a la tarea de disco que mira las fuentes (ya en la 3.0.2; esa tarea dura milisegundos y la compilacion segundos).
- Como el bloque: sin probar con el editor de verdad, en GPU ni en Linux.
