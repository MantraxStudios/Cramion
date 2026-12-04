# NOTAS rm2-scripts (bloque SCRIPTS, segunda tanda: 18/11/2026, terminado el 04/12/2026)

Rama `rm2-scripts` desde `main` (dd0e5ca, 2.8.0 sin publicar). Termina los pendientes de `NOTAS-RM-scripts.md`
(primera tanda): corrutinas desde callbacks y mensajes, orden de ejecucion en Play y en el editor, Time.timeScale,
corrutinas y orden en Visual Scripts / Blueprints, pase propio del dibujo de depuracion, fallos de hardware en
corrutinas, y lo pequeno que quedaba (texto de depuracion, `Debug::draw*` sin coste en el juego).

El trabajo se corto el 18/11 sin compilar (commit 930c30d). El 04/12 se reviso entero, se compilo, se arreglo lo que
estaba mal (ver "Revision del 04/12") y se probo. El bloque v3-cpp va encima de esta rama.

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Scripts: Time.timeScale, corrutinas en Visual Scripts y orden de ejecucion en el editor
- **Time.timeScale** (como Unity; `scripting/GameTime.h`): una escala del tiempo del juego para todo el motor (0 a 100; 1 por defecto). `Time.timeScale` (lectura y escritura), `Time.unscaledDeltaTime` y `Time.unscaledTime` en la API (Visual Scripts, consola) y en C++ (`Time::timeScale()`, `Time::setTimeScale(0.5f)`, `Time::unscaledDeltaTime()`, `Time::unscaledTime()`). La siguen la fisica (y `fixedUpdate`, que sale de sus pasos), los scripts (`Time.deltaTime`, `Delay`, `waitSeconds`, `invoke`, Set Timer), la animacion (RenderSync), las particulas, los efectos (VFX), los fluidos, el 2D, el fuego, las splines, la navegacion, las multitudes, las claves, las cinematicas, las repeticiones, el agua y las senales del mundo de bloques y el video con reloj "Game Time". No la siguen la interfaz, la camara orbital y la del editor, el Profiler, `waitSecondsRealtime`, la red (envios y suavizado van con el tiempo real) ni el audio, salvo con la CVar `time.ScaleAudio` (el tono x la escala). Por defecto 1: nada cambia. El editor la vuelve a 1 al entrar y salir de Play. Igual en el Play del editor, CramionPlayer y el servidor dedicado.
- **Corrutinas en Visual Scripts / Blueprints**: nodos nuevos **Wait Frames** (N frames; 1 = `nextFrame`, 0 sigue sin esperar), **Wait Until** (sigue cuando la condicion se cumple; la mira cada frame) y **Delay (tiempo real)** (sin Time.timeScale), con la misma maquinaria que `Delay` (latentes: no valen en funciones ni en el Construction Script). `invoke` / `invokeRepeating` ya existian como **Set Timer** / **Clear Timer**.
- **Orden de ejecucion tambien en Visual Scripts y Blueprints**: `script.ExecutionOrder` vale tambien para los grafos, por el nombre del `.crgraph` sin extension (`BP_Puerta=-10`): Start, Update, Late Update y Fixed Update. Sin entradas para los grafos, el orden de siempre.
- **Orden de ejecucion en el editor**: Configuracion del motor > *Orden de ejecucion de los scripts*: una tabla con las clases de C++ (con su `kExecutionOrder`) y lo que diga `script.ExecutionOrder`, para marcar, cambiar, anadir o quitar prioridades (se guarda en `ProjectSettings/CVars.json`). Y *Tiempo del juego* (la escala, en Play, y `time.ScaleAudio`).
- **Cambiar el orden en Play** reordena tambien lo ya creado (C++ y Visual Scripts) desde el frame siguiente.
- **`nextFrame()` desde un callback o un mensaje** espera de verdad al frame siguiente: el motor manda a la DLL el frame nuevo (evento `Frame`) antes de un callback o de un mensaje si aun no le llego ningun evento de ese frame. Antes, una corrutina empezada en un callback al principio del frame seguia en el mismo frame.
- **Un fallo de hardware dentro de una corrutina o un invoke** (puntero nulo...) desactiva al script dueno de la corrutina, no al que recibio el evento de fin de frame; las demas corrutinas siguen el frame siguiente. Tras cualquier fallo de hardware el planificador de corrutinas queda en pie. Ademas, parar una corrutina que esta a medias (desde una corrutina que ella empezo, o desde la condicion de `waitUntil`) ya no la destruye mientras corre.
- **Dibujo de depuracion en su propio pase**: en la vista de Escena con Play, `Debug.draw*` ya no se mezcla con los gizmos: conserva su grosor (`debug.draw.LineWidth`) y lo tapado se oculta (antes salia con el grosor del gizmo y en "rayos X"). El gizmo de mover/rotar/escalar sigue encima de todo.
- **Texto de depuracion**: minusculas en versalitas (se distinguen de las mayusculas) y tilde, enie y dieresis con su marca.
- **`Debug::draw*` desde C++** no envia nada en un juego sin `debug.draw.InGame` (pregunta `Debug.drawEnabled` como mucho cada 30 frames).
- **Pruebas (`cramion/Test.h`)**: el tiempo maximo de cada prueba va en tiempo real (una prueba que deja `Time.timeScale` a 0 tambien se corta); `Test::waitSeconds` y el limite de `Test::waitUntil` siguen con el tiempo del juego.
- Manual: pagina nueva *Corrutinas, tiempo y orden* y secciones nuevas en *Visual Scripting* (esperas y orden), *Blueprints*, *Ciclo de vida* y *Pruebas*.
- Pruebas: `CramionCoroutineTests`, `CramionCppScriptTests`, `CramionApiVisualScriptRuntimeTests` y `CramionApiDebugApiTests` con casos nuevos.

## Revision del 04/12 (lo que se arreglo del trabajo a medias)
- **El gizmo de transformar quedaba debajo del dibujo de depuracion**: el pase de depuracion iba despues de todo el de gizmos, tambien de su parte "top". Ahora `OverlayPass::record(..., Parts)` graba lo probado contra la escena (`Tested`), luego va el pase de depuracion y al final la parte `Top` (sin depuracion, `All` como antes).
- **CramionScriptHost**: `coroutineOwner()` (`cramion_co_fault`) se llama tras cualquier fallo de hardware, no solo en `Call`/`CallMany`: constructor, describir, callback, snapshot, restore (`onAfterReload` suele volver a lanzar corrutinas), destructor y mensajes. Sin esto, una corrutina empezada en un callback o en `onAfterReload` que fallaba dejaba `g_co_depth`/`g_co_running` a medias y el planificador dejaba de compactar y de destruir lo parado.
- **SDK (`coFault`)**: tambien vuelve `g_current_script` y `g_unowned` a nulo (el fallo se salto los destructores de `CurrentScript`: los callbacks registrados despues se habrian apuntado a un script muerto).
- **`CppScripts::callEvent`**: si la duena de la corrutina que fallo es la misma instancia que recibio la llamada (la empezo ahi), la llamada cuenta como fallida (antes devolvia "bien" siempre).
- **Visual Scripts**: *Wait Frames* con 0 (o menos, o NaN) sigue sin esperar, como `co_await waitFrames(0)` (antes esperaba siempre un frame). El orden por grafo calcula el nombre del `.crgraph` una vez al cargarlo (en UTF-8, sin `std::filesystem`: en Windows `path(string)` lo leia como ANSI y un grafo con tilde no casaba) y la prioridad una vez por instancia y frame (no en cada comparacion del `stable_sort`).
- **SdkGen**: `Time.timeScale`, `Time.unscaledDeltaTime` y `Time.unscaledTime` no se generan en `Api.gen.h` (van a mano y con tipos en `Script.h`; generados chocaban: dos `Time::timeScale()` en el mismo ambito).
- **Editor**: los textos de Configuracion del motor tenian las tildes rotas (UTF-8 doble: "AÃ±adir"); el nombre que se anade a la tabla de orden se recorta (el lector de la CVar quita los espacios y "Jugador " no casaba nunca); el control de la escala solo se puede tocar en Play (fuera de Play no serviria: vuelve a 1 al entrar) y lo explica su ayuda.
- **Editor**: el aviso de "la fisica se ralentiza" cuenta sus 5 s con el tiempo real (con la escala a 0 no volvia a avisar).
- **Mundo de bloques**: el agua que corre, las senales (circuitos) y el tiempo de sus shaders siguen a Time.timeScale en el juego y en el Play del editor (antes iban con el tiempo real: con la escala a 0 el agua seguia corriendo). Con escala 1, el mismo delta de siempre.
- **`Test.h`**: el tiempo maximo de cada prueba, en tiempo real (`Time.unscaledDeltaTime`; si no llega, el `dt` de siempre).
- **Textos**: comentarios de `Time::setTimeScale` / `Time::unscaledTime` (salen en la referencia de C++ del manual) y la descripcion del nodo *Wait Frames*.
- **Pruebas que fallaban**: `CppScriptTests` escribia los scripts de esta tanda en `Scripts/Mensajes.cpp`, el mismo archivo que los de los mensajes (`Buzon`, `Preguntador`): los pisaba y fallaban 4 comprobaciones de antes. Ahora van en `Scripts/Tanda2.cpp`. El marcador del orden (`MarcaX`/`MarcaY`) buscaba el objeto "Orden2" por su nombre, que la prueba vaciaba cada frame: ahora lo busca una vez. En `VisualScriptRuntimeTests`, el *Delay (tiempo real)* iba en el mismo *Sequence* que las otras esperas y un *Sequence* sigue con su siguiente salida cuando termina la espera (asi era ya antes): empezaba tarde. Ahora va en su propio Custom Event. El manual de Visual Scripting lo explica (seccion *Esperas*).
- **Prueba nueva de `Test.h`**: el script `CramionTests` con `Time.timeScale = 0` corta por tiempo real una prueba que espera tiempo del juego y despues corre la siguiente.

## Archivos tocados

Nuevos:
- `CramionCore/include/CramionCore/scripting/GameTime.h`, `CramionCore/src/scripting/GameTime.cpp`: escala, delta real, indice de frame del bucle, `time.ScaleAudio`.
- `docs-src/pages/corrutinas.html` (registrada en `docs-src/pages.json`, Primeros pasos, tras Ciclo de vida).
- `NOTAS-RM2-scripts.md` (esto).

Modificados (bloques localizados):
- `CramionCore/sdk/cramion/CppProtocol.h`: evento `Frame` (tras `Time`; `kAbiVersion` no cambia: una DLL anterior lo ignora).
- `CramionCore/sdk/cramion/ScriptMain.cpp`: `g_co_running` pasa a pila (las corrutinas e invoke en curso; `coRelease` no destruye ninguna de ellas), `coFault()` (deja el planificador y el script en curso a cero) y la exportacion opcional `cramion_co_fault()`, el evento `Frame`, la condicion de `waitUntil` cuenta como en curso.
- `CramionCore/sdk/cramion/Coroutine.h`: `coFault` y comentarios.
- `CramionCore/sdk/cramion/Script.h`: `Time::timeScale/setTimeScale/unscaledDeltaTime/unscaledTime`; `detail::drawOn()` y su uso en `Debug::draw*`.
- `CramionCore/sdk/cramion/Test.h`: el tiempo maximo de cada prueba en tiempo real.
- `CramionCore/tools/SdkGen.cpp`: `Time.timeScale`, `Time.unscaledDeltaTime`, `Time.unscaledTime` en `kSkipMembers`.
- `CramionCore/include/CramionCore/scripting/CppScriptIpc.h`: `Status::CrashOwner` (con el id de la duena tras el texto; tambien en los registros de `CallMany`).
- `CramionCore/include/CramionCore/scripting/CppScripts.h`: `classExecutionOrder(cls)` (para el editor).
- `CramionCore/src/scripting/CppScripts.cpp`: `fault_owner` y `faultOwner` (culpa a la duena), `ensureFrame` (evento `Frame` antes de callbacks y mensajes), `refreshOrders` (cambio de `script.ExecutionOrder` en Play), `classExecutionOrder`.
- `CramionEditor/host/ScriptHost.cpp`: carga `cramion_co_fault` (opcional), `coroutineOwner()` (protegido, trabajo 8) tras cada fallo de hardware; `CrashOwner` en `Call` y `CallMany`.
- `CramionCore/src/scripting/native/CoreApi.cpp`: `Time.timeScale`, `Time.unscaledDeltaTime`, `Time.unscaledTime`.
- `CramionCore/src/scripting/native/NetworkApi.cpp`: la red con el tiempo real si la escala no es 1.
- `CramionCore/src/audio/Audio.cpp`: tono x `gametime::audioPitch()` (1 sin `time.ScaleAudio`).
- `CramionCore/src/scripting/VisualScript.cpp`: nodos `flow.wait_frames`, `flow.wait_until`, `flow.delay_realtime`.
- `CramionCore/src/scripting/native/VisualScriptRuntime.cpp`: esos nodos (`Pending` con frames, tiempo real y frame de inicio), orden por grafo (`order()` + `refreshGraphOrders`, nombre del grafo en `Loaded::name`).
- `CramionEditor/player/PlayerMain.cpp`, `CramionEditor/server/ServerMain.cpp`, `CramionEditor/src/EditorApp.cpp`, `CramionEditor/src/EditorPhysics.cpp`: `gametime::beginFrame` y el delta escalado a los sistemas del juego; el editor la pone a 1 al entrar y salir de Play; el audio del editor con el tiempo real.
- `CramionEditor/src/EditorCppScripts.cpp`: secciones *Orden de ejecucion de los scripts* y *Tiempo del juego* en Configuracion del motor.
- `CramionFX/include/CramionFX/vk/OverlayPass.h`, `CramionFX/src/vk/OverlayPass.cpp`: `OverlayPass::Parts` (`All`, `Tested`, `Top`) en `record` (por defecto `All`: como antes).
- `CramionFX/include/CramionFX/vk/VulkanRenderer.h`, `CramionFX/src/vk/VulkanRenderer.cpp`: `debug_overlay_pass_` (un `OverlayPass` propio); `overlay_merged_` desaparece; en el mismo renderizado: gizmos probados, depuracion y la parte "top" de los gizmos. Mismo pase ("Gizmos 3D"), mismas barreras, sin shaders nuevos ni push constants nuevas.
- `CramionFX/include/CramionFX/vk/StrokeFont.h`, `CramionFX/src/vk/StrokeFont.cpp`: versalitas y marcas.
- Manual: `docs-src/pages.json`, `docs-src/pages/visual-scripting.html` (seccion *Esperas y temporizadores*, esperas dentro de un *Sequence* o un bucle, orden por grafo), `docs-src/pages/blueprints.html` (esperas y orden por el nombre del grafo), `docs-src/pages/ciclo-de-vida.html`, `docs-src/pages/pruebas.html`, `docs-src/gen_cpp_api.py` (notas al final de *Time* y *Debug*). `docs/manual` no se regenero.
- Pruebas: `CramionCore/tests/CoroutineTests.cpp`, `CramionCore/tests/CppScriptTests.cpp`, `CramionCore/tests/native/VisualScriptRuntimeTests.cpp`, `CramionCore/tests/native/DebugApiTests.cpp`.

## CVars nuevas
| CVar | Defecto | Que |
|---|---|---|
| `time.ScaleAudio` | false | Time.timeScale cambia tambien el tono del audio (guardada en el proyecto) |

(`script.ExecutionOrder` ya existia: ahora vale tambien para los grafos y en mitad del Play.)

## API nueva
- API normal: `Time.timeScale` (propiedad con escritura, 0 a 100), `Time.unscaledDeltaTime`, `Time.unscaledTime`.
- SDK de C++: `Time::timeScale()`, `Time::setTimeScale(float)`, `Time::unscaledDeltaTime()`, `Time::unscaledTime()`.
- Visual Scripts: nodos *Wait Frames*, *Wait Until*, *Delay (tiempo real)*.
- Protocolo: evento `Frame`, exportacion opcional `cramion_co_fault()`, `ipc::Status::CrashOwner`. El ABI (`kAbiVersion`) no cambia; el motor y CramionScriptHost van juntos.
- `Api.gen.h` / `EntityApi.gen.inc`: sin cambios. `cramion_sdkgen` (04/12, `build-rm`) dice "680 funciones, 8 propiedades, 197 de entidad" y deja los dos iguales a los de `main`: lo nuevo de `Time` va a mano (con tipos) en `Script.h` y esta en `kSkipMembers` de `SdkGen.cpp`.

## Pruebas y resultado (Release, clang, build-rm)
Compilado con `v3-tanda/compila.sh` en `build-rm` (Release, clang, Ninja): CramionCore, CramionScriptHost, cramion_sdkgen,
CramionEditor, CramionPlayer, CramionServer y las pruebas de abajo, sin errores. Avisos: solo los de siempre en los
archivos tocados (campos sin inicializar en `VisualScript*.cpp`, `getenv`, `sscanf`) y `CoroutineTests.cpp:200`
(`dt` sin usar, de la primera tanda). Cada prueba con `v3-tanda/bajo.sh`, de una en una:

| Prueba | Resultado |
|---|---|
| `CramionCoroutineTests` | 42 comprobaciones, 0 fallos |
| `CramionCppScriptTests` | 107 comprobaciones, 0 fallos (en una pasada anterior, con el PC cargado por otras compilaciones, fallaron las 2 de `clang-format`: tardo mas de sus 20 s en arrancar; esta rama no toca el formateador y pasaron antes y despues) |
| `CramionApiVisualScriptRuntimeTests` | 120 comprobaciones, 0 fallos |
| `CramionApiDebugApiTests` | 54 comprobaciones, 0 fallos |
| `CramionScriptingTests` | 40 comprobaciones, 0 fallos |
| `CramionApiCoreApiTests` | 159 comprobaciones, 0 fallos |
| `CramionApiTestApiTests` | 42 comprobaciones, 0 fallos |
| `CramionApiNetworkApiTests` | 44 comprobaciones, 0 fallos (solo local) |

Casos nuevos de esta tanda: en `CramionCppScriptTests`, orden de los ajustes del proyecto y su cambio en Play,
`Time::setTimeScale` desde C++, el fallo de hardware en una corrutina culpa a su duena (desde el `Time` del frame y desde
el mismo `start()` que la empieza, con lotes y sin ellos), `nextFrame` desde mensajes, el limite de `Test.h` en tiempo
real (el script `CramionTests` con `Time.timeScale = 0`); en `CramionCoroutineTests`, el evento `Frame` (`nextFrame`
desde un mensaje), parar una corrutina a medias y `cramion_co_fault`; en `CramionApiVisualScriptRuntimeTests`, *Wait Frames* (2 y 0), *Wait Until*,
*Delay (tiempo real)* con la escala a 0 y el orden por grafo (tambien cambiado en Play); en `CramionApiDebugApiTests`,
versalitas y marcas del texto.

No se corrieron: lo que abre ventana o usa la GPU (prohibido en esta tanda) ni `CramionTemplateTests` (lenta, del
editor: juega cada plantilla; los scripts de las plantillas no cambian).

## Pendiente (y por que)
- **`Test.h` sobre `cramion::Task`**: no se unifico a proposito. `Test::Task` lo mueve el corredor de pruebas (con tiempo maximo por prueba, limite en `waitUntil`, fallo de la prueba y resultados para el editor/`--run-tests`) y lo usan las pruebas de Horizonz; reescribirlo no aporta nada al juego y arriesga romperlas. Siguen las dos, cada una en lo suyo (solo cambia que el tiempo maximo va en tiempo real).
- **Fondo del texto de depuracion**: no. El texto es de alto constante en pixeles y el pase solo tiene lineas y triangulos en el mundo (un fondo exigiria otro tipo de primitiva en pantalla en `OverlayPass`). Los caracteres fuera de Latin-1 basico siguen saliendo como '?'.
- **Corrutinas en Visual Scripts con resultado / esperar a otra corrutina**: no hay `co_await` de otro grafo (los grafos no tienen corrutinas con valor); las esperas cubren frames, segundos (juego/real) y condicion.
- **Fallo de hardware fuera del proceso aparte**: en el juego exportado con `script.cpp.InProcess` no hay proteccion (como antes: un fallo cierra el juego). La corrutina que fallo se pierde sin destruir su marco (fuga pequena; destruirlo a medias seria peor).
- **Un callback que falla por hardware** sigue culpandose al proceso como antes (el motor no sabe de que script es el callback); solo se deja el planificador en pie.
- **Tras un fallo de hardware en una corrutina**, las demas corrutinas de ese frame que aun no habian corrido siguen en el frame siguiente (se pierde un frame de espera, no se salta ninguna).
- **`Delay (tiempo real)` de Visual Scripts** suma el tiempo real de cada frame del juego (con el editor en pausa no corre); `waitSecondsRealtime` de C++ mira el reloj (como `WaitForSecondsRealtime` de Unity: la pausa del editor tambien cuenta). Se dejo asi: cada uno con su maquinaria; documentado.
- **Nada probado en GPU ni en el editor** (prohibido en esta tanda): ver "Probar a mano".

## Riesgos
- **Delta escalado en los bucles**: con escala 1 el valor es exactamente el mismo de antes (`beginFrame` devuelve `dt` sin multiplicar). Con otra escala cambian muchos sistemas a la vez; lo que no la deba seguir y la siga se vera en pruebas a mano.
- **Evento Frame**: un viaje mas solo cuando hay callbacks o mensajes en un frame en que la DLL aun no recibio nada (normalmente ya llego algo en el lote de fisica). Una DLL anterior lo ignora.
- **`CrashOwner`**: cambia el formato de la respuesta de `CallMany` solo para ese estado; motor y CramionScriptHost se publican juntos (un host viejo con motor nuevo, o al reves, no se mezclan).
- **Orden de Visual Scripts**: solo cambia si `script.ExecutionOrder` nombra un grafo. Un `.crgraph` que se llame como una clase de C++ comparte su prioridad (mismo espacio de nombres; documentado en la ventana y en el manual).
- **`Debug::draw*`**: una consulta sincrona (`Debug.drawEnabled`) cada 30 frames si se dibuja; un cambio de `debug.draw.InGame` en mitad del juego tarda hasta medio segundo.
- **`Test.h`**: una consulta sincrona mas por frame (`Time.unscaledDeltaTime`) mientras corren las pruebas. Una prueba que usaba camara lenta y esperaba mas de su tiempo maximo en tiempo del juego ahora se corta antes (no habia ninguna: la escala es nueva).
- **Texto de depuracion**: las minusculas ya no se ven iguales que las mayusculas (versalitas); las tildes anaden trazos.
- **Pase de depuracion propio**: un segundo `OverlayPass` (tres pipelines y un buffer por frame en vuelo mas: poca memoria). Con depuracion y gizmos a la vez, el de gizmos se graba en dos trozos (vuelve a enlazar su buffer y su pipeline "top"). Mismo renderizado y barreras que antes.

## Probar a mano (GPU / editor)
1. Editor, Play con `Debug::drawLine/drawSphere` (con y sin profundidad) en la vista de **Escena** con gizmos visibles y un objeto seleccionado: las lineas de depuracion con su grosor (2 px) y las tapadas ocultas; los gizmos como siempre (rayos X) y el gizmo de mover/rotar/escalar encima de la depuracion. En la vista de Juego, igual que antes.
2. `Debug.drawText` con "Arbol ñu Ünico" (tildes): versalitas y marcas legibles a 14 px.
3. Consola en Play: `Time.timeScale = 0.25`: personajes, fisica, animaciones, particulas y VFX a camara lenta; la interfaz y la camara del editor normales; el audio igual (con `time.ScaleAudio true`, mas grave). `Time.timeScale = 0`: todo parado salvo la interfaz; parar y volver a Play: escala 1.
4. CramionPlayer y el servidor dedicado con un script que cambie la escala: igual; la red sigue enviando con la escala a 0.
5. Configuracion del motor > Orden de ejecucion: marcar una clase, cambiar su prioridad en Play y ver el orden de sus `update` (y de un Visual Script por el nombre de su grafo); se guarda en `ProjectSettings/CVars.json`. Tiempo del juego: el control solo se puede mover en Play; las tildes de los textos se ven bien.
6. Un Visual Script con *Wait Frames* (1 y 0), *Wait Until* y *Delay (tiempo real)* (en Play y con Time.timeScale = 0).
7. Un script de C++ con una corrutina que lee un puntero nulo: la Consola culpa a ese script ("en una corrutina o un invoke") y los demas siguen. Lo mismo con una corrutina empezada en un mensaje (`on("OnBoton", ...)`), en un callback (`Input.bindAction`, `Network.on`...) y en `onAfterReload`: tras el fallo, las corrutinas de los demas scripts siguen.
8. Ventana de Pruebas con una prueba que haga `Time::setTimeScale(0)` y espere: se corta a los 30 s reales.
9. Horizonz: Play de la escena Main y el servidor dedicado sin cambios visibles (escala 1, sin entradas nuevas en `script.ExecutionOrder`).
