# NOTAS rm2-scripts (bloque SCRIPTS, segunda tanda, 18/11/2026)

Rama `rm2-scripts` desde `main` (dd0e5ca, 2.8.0 sin publicar). Termina los pendientes de `NOTAS-RM-scripts.md`
(primera tanda): corrutinas desde callbacks y mensajes, orden de ejecucion en Play y en el editor, Time.timeScale,
corrutinas y orden en Visual Scripts / Blueprints, pase propio del dibujo de depuracion, fallos de hardware en
corrutinas, y lo pequeno que quedaba (texto de depuracion, `Debug::draw*` sin coste en el juego).

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Scripts: Time.timeScale, corrutinas en Visual Scripts y orden de ejecucion en el editor
- **Time.timeScale** (como Unity; `scripting/GameTime.h`): una escala del tiempo del juego para todo el motor. `Time.timeScale` (lectura y escritura), `Time.unscaledDeltaTime` y `Time.unscaledTime` en la API (Visual Scripts, consola) y en C++ (`Time::timeScale()`, `Time::setTimeScale(0.5f)`, `Time::unscaledDeltaTime()`, `Time::unscaledTime()`). La siguen la fisica (y `fixedUpdate`, que sale de sus pasos), los scripts (`Time.deltaTime`, `Delay`, `waitSeconds`, `invoke`, Set Timer), la animacion (RenderSync), las particulas, los efectos (VFX), los fluidos, el 2D, el fuego, las splines, la navegacion, las multitudes, las claves, las cinematicas, las repeticiones y el video (con su reloj "sin escalar" aparte). No la siguen la interfaz, la camara orbital, el Profiler, `waitSecondsRealtime`, la red (envios y suavizado van con el tiempo real) ni el audio, salvo con la CVar `time.ScaleAudio` (el tono x la escala). Por defecto 1: nada cambia. El editor la vuelve a 1 al entrar y salir de Play. Igual en el Play del editor, CramionPlayer y el servidor dedicado.
- **Corrutinas en Visual Scripts / Blueprints**: nodos nuevos **Wait Frames** (N frames; 1 = `nextFrame`), **Wait Until** (sigue cuando la condicion se cumple; la mira cada frame) y **Delay (tiempo real)** (sin Time.timeScale), con la misma maquinaria que `Delay` (latentes: no valen en funciones ni en el Construction Script). `invoke` / `invokeRepeating` ya existian como **Set Timer** / **Clear Timer**.
- **Orden de ejecucion tambien en Visual Scripts**: `script.ExecutionOrder` vale tambien para los grafos, por el nombre del `.crgraph` sin extension (`Puerta=-10`). Sin entradas para los grafos, el orden de siempre.
- **Orden de ejecucion en el editor**: Configuracion del motor > *Orden de ejecucion de los scripts*: una tabla con las clases de C++ (con su `kExecutionOrder`) y lo que diga `script.ExecutionOrder`, para marcar, cambiar, anadir o quitar prioridades (se guarda en `ProjectSettings/CVars.json`). Y *Tiempo del juego* (escala y `time.ScaleAudio`).
- **Cambiar el orden en Play** reordena tambien lo ya creado (C++ y Visual Scripts) desde el frame siguiente.
- **`nextFrame()` desde un callback o un mensaje** espera de verdad al frame siguiente: el motor manda a la DLL el frame nuevo (evento `Frame`) antes de un callback o de un mensaje si aun no le llego ningun evento de ese frame. Antes, una corrutina empezada en un callback al principio del frame seguia en el mismo frame.
- **Un fallo de hardware dentro de una corrutina o un invoke** (puntero nulo...) desactiva al script dueno de la corrutina, no al que recibio el evento de fin de frame; las demas corrutinas siguen el frame siguiente. Ademas, parar una corrutina que esta a medias (desde una corrutina que ella empezo, o desde la condicion de `waitUntil`) ya no la destruye mientras corre.
- **Dibujo de depuracion en su propio pase**: en la vista de Escena con Play, `Debug.draw*` ya no se mezcla con los gizmos: conserva su grosor (`debug.draw.LineWidth`) y lo tapado se oculta (antes salia con el grosor del gizmo y en "rayos X").
- **Texto de depuracion**: minusculas en versalitas (se distinguen de las mayusculas) y tilde, enie y dieresis con su marca.
- **`Debug::draw*` desde C++** no envia nada en un juego sin `debug.draw.InGame` (pregunta `Debug.drawEnabled` como mucho cada 30 frames).
- Pruebas: `CramionCoroutineTests`, `CramionCppScriptTests`, `CramionApiVisualScriptRuntimeTests` y `CramionApiDebugApiTests` con casos nuevos.

## Archivos tocados

Nuevos:
- `CramionCore/include/CramionCore/scripting/GameTime.h`, `CramionCore/src/scripting/GameTime.cpp`: escala, delta real, indice de frame del bucle, `time.ScaleAudio`.
- `NOTAS-RM2-scripts.md` (esto).

Modificados (bloques localizados):
- `CramionCore/sdk/cramion/CppProtocol.h`: evento `Frame` (tras `Time`; `kAbiVersion` no cambia: una DLL anterior lo ignora).
- `CramionCore/sdk/cramion/ScriptMain.cpp`: `g_co_running` pasa a pila (las corrutinas e invoke en curso; `coRelease` no destruye ninguna de ellas), `coFault()` y la exportacion opcional `cramion_co_fault()`, el evento `Frame`, la condicion de `waitUntil` cuenta como en curso.
- `CramionCore/sdk/cramion/Coroutine.h`: `coFault` y comentarios.
- `CramionCore/sdk/cramion/Script.h`: `Time::timeScale/setTimeScale/unscaledDeltaTime/unscaledTime`; `detail::drawOn()` y su uso en `Debug::draw*`.
- `CramionCore/include/CramionCore/scripting/CppScriptIpc.h`: `Status::CrashOwner` (con el id de la duena tras el texto; tambien en los registros de `CallMany`).
- `CramionCore/include/CramionCore/scripting/CppScripts.h`: `classExecutionOrder(cls)` (para el editor).
- `CramionCore/src/scripting/CppScripts.cpp`: `fault_owner` y `faultOwner` (culpa a la duena), `ensureFrame` (evento `Frame` antes de callbacks y mensajes), `refreshOrders` (cambio de `script.ExecutionOrder` en Play), `classExecutionOrder`.
- `CramionEditor/host/ScriptHost.cpp`: carga `cramion_co_fault` (opcional), `coroutineOwner()` (protegido, trabajo 8) tras cada fallo de hardware; `CrashOwner` en `Call` y `CallMany`.
- `CramionCore/src/scripting/native/CoreApi.cpp`: `Time.timeScale`, `Time.unscaledDeltaTime`, `Time.unscaledTime`.
- `CramionCore/src/scripting/native/NetworkApi.cpp`: la red con el tiempo real si la escala no es 1.
- `CramionCore/src/audio/Audio.cpp`: tono x `gametime::audioPitch()` (1 sin `time.ScaleAudio`).
- `CramionCore/src/scripting/VisualScript.cpp`: nodos `flow.wait_frames`, `flow.wait_until`, `flow.delay_realtime`.
- `CramionCore/src/scripting/native/VisualScriptRuntime.cpp`: esos nodos (`Pending` con frames, tiempo real y frame de inicio), orden por grafo (`order()` + `refreshGraphOrders`).
- `CramionEditor/player/PlayerMain.cpp`, `CramionEditor/server/ServerMain.cpp`, `CramionEditor/src/EditorApp.cpp`, `CramionEditor/src/EditorPhysics.cpp`: `gametime::beginFrame` y el delta escalado a los sistemas del juego; el editor la pone a 1 al entrar y salir de Play; el audio del editor con el tiempo real.
- `CramionEditor/src/EditorCppScripts.cpp`: secciones *Orden de ejecucion de los scripts* y *Tiempo del juego* en Configuracion del motor.
- `CramionFX/include/CramionFX/vk/VulkanRenderer.h`, `CramionFX/src/vk/VulkanRenderer.cpp`: `debug_overlay_pass_` (un `OverlayPass` propio); `overlay_merged_` desaparece; gizmos y depuracion se graban uno tras otro en el mismo renderizado.
- `CramionFX/include/CramionFX/vk/StrokeFont.h`, `CramionFX/src/vk/StrokeFont.cpp`: versalitas y marcas.
- Pruebas: `CramionCore/tests/CoroutineTests.cpp`, `CramionCore/tests/CppScriptTests.cpp`, `CramionCore/tests/native/VisualScriptRuntimeTests.cpp`, `CramionCore/tests/native/DebugApiTests.cpp`.

## CVars nuevas
| CVar | Defecto | Que |
|---|---|---|
| `time.ScaleAudio` | false | Time.timeScale cambia tambien el tono del audio |

(`script.ExecutionOrder` ya existia: ahora vale tambien para los grafos y en mitad del Play.)

## API nueva
- API normal: `Time.timeScale` (propiedad con escritura), `Time.unscaledDeltaTime`, `Time.unscaledTime`.
- SDK de C++: `Time::timeScale()`, `Time::setTimeScale(float)`, `Time::unscaledDeltaTime()`, `Time::unscaledTime()`.
- Visual Scripts: nodos *Wait Frames*, *Wait Until*, *Delay (tiempo real)*.
- Protocolo: evento `Frame`, exportacion opcional `cramion_co_fault()`, `ipc::Status::CrashOwner`. El ABI (`kAbiVersion`) no cambia; el motor y CramionScriptHost van juntos.
- `Api.gen.h`: RESULTADO_SDKGEN

## Pruebas y resultado (Release, clang, build-rm)
RESULTADOS

## Pendiente (y por que)
- **`Test.h` sobre `cramion::Task`**: no se unifico a proposito. `Test::Task` lo mueve el corredor de pruebas (con tiempo maximo por espera, fallo de la prueba y resultados para el editor/`--run-tests`) y lo usan las pruebas de Horizonz; reescribirlo no aporta nada al juego y arriesga romperlas. Siguen las dos, cada una en lo suyo.
- **Fondo del texto de depuracion**: no. El texto es de alto constante en pixeles y el pase solo tiene triangulos en el mundo (un fondo exigiria otro tipo de primitiva en pantalla en `OverlayPass`). Los caracteres fuera de Latin-1 basico siguen saliendo como '?'.
- **Corrutinas en Visual Scripts con resultado / esperar a otra corrutina**: no hay `co_await` de otro grafo (los grafos no tienen corrutinas con valor); las esperas cubren frames, segundos (juego/real) y condicion.
- **Fallo de hardware fuera del proceso aparte**: en el juego exportado con `script.cpp.InProcess` no hay proteccion (como antes: un fallo cierra el juego). La corrutina que fallo se pierde sin destruir su marco (fuga pequena; destruirlo a medias seria peor).
- **Un callback que falla por hardware** sigue culpandose al proceso como antes (el motor no sabe de que script es el callback); solo se deja el planificador en pie.

## Riesgos
- **Delta escalado en los bucles**: con escala 1 el valor es exactamente el mismo de antes (`beginFrame` devuelve `dt` sin multiplicar). Con otra escala cambian muchos sistemas a la vez; lo que no la deba seguir y la siga se vera en pruebas a mano.
- **Evento Frame**: un viaje mas solo cuando hay callbacks o mensajes en un frame en que la DLL aun no recibio nada (normalmente ya llego algo en el lote de fisica). Una DLL anterior lo ignora.
- **`CrashOwner`**: cambia el formato de la respuesta de `CallMany` solo para ese estado; motor y CramionScriptHost se publican juntos (un host viejo con motor nuevo, o al reves, no se mezclan).
- **Orden de Visual Scripts**: solo cambia si `script.ExecutionOrder` nombra un grafo. Un `.crgraph` que se llame como una clase de C++ comparte su prioridad (mismo espacio de nombres; documentado en la ventana).
- **`Debug::draw*`**: una consulta sincrona (`Debug.drawEnabled`) cada 30 frames si se dibuja; un cambio de `debug.draw.InGame` en mitad del juego tarda hasta medio segundo.
- **Texto de depuracion**: las minusculas ya no se ven iguales que las mayusculas (versalitas); las tildes anaden trazos.
- **Pase de depuracion propio**: un segundo `OverlayPass` (tres pipelines y un buffer por frame en vuelo mas: poca memoria). Mismo renderizado y barreras que antes.

## Probar a mano (GPU / editor)
1. Editor, Play con `Debug::drawLine/drawSphere` (con y sin profundidad) en la vista de **Escena** con gizmos visibles: las lineas de depuracion con su grosor (2 px) y las tapadas ocultas; los gizmos como siempre (5 px, rayos X). En la vista de Juego, igual que antes.
2. `Debug.drawText` con "Arbol ñu Ünico" (tildes): versalitas y marcas legibles a 14 px.
3. Consola en Play: `Time.timeScale = 0.25`: personajes, fisica, animaciones, particulas y VFX a camara lenta; la interfaz y la camara del editor normales; el audio igual (con `time.ScaleAudio true`, mas grave). `Time.timeScale = 0`: todo parado salvo la interfaz; parar y volver a Play: escala 1.
4. CramionPlayer y el servidor dedicado con un script que cambie la escala: igual; la red sigue enviando con la escala a 0.
5. Configuracion del motor > Orden de ejecucion: marcar una clase, cambiar su prioridad en Play y ver el orden de sus `update` (y de un Visual Script por el nombre de su grafo); se guarda en `ProjectSettings/CVars.json`.
6. Un Visual Script con *Wait Frames*, *Wait Until* y *Delay (tiempo real)* (en Play y con Time.timeScale = 0).
7. Un script de C++ con una corrutina que lee un puntero nulo: la Consola culpa a ese script ("en una corrutina o un invoke") y los demas siguen.
8. Horizonz: Play de la escena Main y el servidor dedicado sin cambios visibles (escala 1, sin entradas nuevas en `script.ExecutionOrder`).
