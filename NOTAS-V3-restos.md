# Notas del bloque RESTOS (rama v3-restos)

Base: main (dd0e5ca, 2.8.0). Restos del ROADMAP para la 3.0: estado de macros por llamada y deshacer al renombrar
Blueprints; rejilla por tamano y deshacer sin huellas del mundo entero en el World Partition; FFmpeg repartido con el
editor, los juegos y Android, y politica de dominio para rtsp://; tres arreglos del renderizador (histeresis de lo
diminuto por identidad, margen de cascadas sin copia a mano, atlas de lightmaps con VMA y subida sin esperar); menos
`vkDeviceWaitIdle` en pleno juego; vibracion del mando en Android y mandos HID genericos en Windows.

Compilan CramionFX, CramionDM, CramionCore, CramionEditor y las siete suites de abajo (todas pasan). Nada probado en
GPU, con ventana ni con mando (reglas de la tanda).

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Visual Scripting y Blueprints
- **Estado por llamada en las macros** (como Unreal): Do Once, Gate, Do N, Flip Flop, MultiGate, los Break de los
  bucles y el Retriggerable Delay de dentro de una macro guardan su estado **por cada llamada**
  (por la cadena de llamadas a macro en marcha), no uno por objeto. Dos llamadas a una macro con un Do Once disparan
  una vez cada una; un Gate cuyo *Start Closed* es una entrada de la macro empieza como diga esa entrada en cada
  llamada. Recompilar el grafo olvida el estado de los nodos y llamadas que cambiaron. CVar
  **`script.vs.MacroStatePerCall`** (1, guardada): 0 = uno por objeto, como antes de la 3.0.
- **Renombrar o mover un Blueprint** reescribe tambien el historial de deshacer y rehacer de **todas las pestanas de
  escena** (y el mundo congelado al dar Play): deshacer despues de renombrar ya no vuelve a la ruta vieja del
  `.crgraph` (que ya no existe) y el cambio de ruta no es un paso que se pueda deshacer.

### World Partition
- **Rejilla por tamano** (`WorldPartition::auto_grid`, apagada; `auto_grid_ratio`, 1): los objetos que no piden
  rejilla ni tienen la etiqueta de una van a la rejilla (de las sin etiqueta, contando la principal) de celda mas
  pequena en la que caben (tamano x margen); si no caben en ninguna, a la de celda mas grande. El tamano (lado mayor
  en XZ de la caja de mundo del objeto y sus hijos activos) lo mide el editor al guardar, al dar Play y con *Medir
  tamanos ahora*, y queda en `PartitionObject::size` (*Tamano medido*): el juego exportado y el servidor reparten
  igual sin medir. Sin medir, a la principal. Escenas de antes: igual (apagada y `size` 0).
- **Deshacer con celdas entrando**: cuando entran y salen celdas en el editor, el historial ya no calcula las huellas
  del mundo entero en cada frame (`UndoHistory::absorb`): solo registra las entidades nuevas, olvida las que se fueron
  y pone al dia el orden de los hijos; lo demas que haya cambiado sigue pendiente para el siguiente paso. Con el origen
  flotante movido, o con la CVar **`editor.undo.AbsorbCells`** (1, guardada) a 0, como antes (`sync`).

### Video
- **FFmpeg repartido** (`CRAMION_WITH_FFMPEG`): sus DLL (avformat, avcodec, avutil, swscale, swresample y, si estan,
  avfilter, avdevice, postproc) de `CRAMION_FFMPEG_ROOT/bin` (o del prefijo de pkg-config en MSYS2) se copian junto
  al editor con su licencia (`ffmpeg-LICENSE.txt`), entran en el zip de la version (`licencias/FFmpeg-LICENSE.txt`) y
  la exportacion de Windows las copia junto a cada juego (como las demas DLL del editor). En Linux, las `libav*.so`
  de `CRAMION_FFMPEG_ROOT/lib`. Si no se encuentran, aviso al configurar.
- **FFmpeg en Android**: `CRAMION_FFMPEG_ANDROID_ROOT` (carpeta con `<abi>/include` y `<abi>/lib`) llega al
  ExternalProject de cada ABI (`-DCRAMION_WITH_FFMPEG=ON -DCRAMION_FFMPEG_ROOT=<carpeta>/<abi>`), sus `.so` se copian
  junto a `libmain.so` y la exportacion a Android las mete en `lib/<abi>/` del APK/AAB. Un ABI sin FFmpeg va sin el
  (aviso).
- **Politica de dominio para `rtsp://` y `rtmp://`** sin cifrar, como `http://` y `ws://`: CVar
  **`video.StreamInsecure`** (1, guardada): 0 solo este PC, 1 tambien la red local (10/8, 172.16/12, 192.168/16,
  fc00::/7), 2 cualquiera (solo con trucos). Una IP escrita se mira al validar la URL; un nombre, al conectar (todas
  sus direcciones tienen que ser locales). `rtsps://` y `rtmps://`, a cualquier sitio.

### Render
- La **histeresis de lo diminuto** (ocultar lo que mide menos de un pixel y volver a 1.25 veces) va por la identidad
  del actor (`ActorMotion::tiny`) en lugar de por su indice: un actor que entra o sale ya no cambia la de los demas.
- `ShadowCascades::kDefaultCasterMargin` (60 m): el margen de las cascadas por defecto ya no esta copiado a mano en
  `VulkanRenderer::updateUniforms`.
- **Atlas de lightmaps con VMA y subida sin esperar**: la imagen va por VMA (como las texturas) y se sube con un
  `UploadBatch` (cola de transferencia si hay) sin bloquear el hilo principal; se adopta al empezar el frame en que
  la GPU termino (1-2 frames sin lightmaps mientras tanto) y el atlas anterior se suelta cuando la GPU deja de usarlo.
  Cada hueco de frame reescribe su set tras su fence (pantalla y sondas). La sonda de la camara no se captura
  mientras sube y el horneado de Reflection Probes lo adopta antes (si no, salian sin lightmaps).
  `CRAMION_LIGHTMAP_SYNC=1`: subida con espera, como antes.
- **Menos `vkDeviceWaitIdle` en pleno juego**: cambiar las sombras locales, la resolucion de render (el presupuesto
  adaptativo la mueve) y el filtrado de texturas espera solo a los frames en vuelo (`waitFramesInFlight`, con tope)
  en lugar de parar toda la GPU (y la cola de transferencia del streaming). `CRAMION_REPLACE_WAIT_IDLE=1`: como antes.

### Mandos
- **Android: vibracion del mando** (`Input::setGamepadVibration`): el mando que se uso por ultima vez, con la fuerza
  del motor mayor (variable si el mando lo admite; si no, encendido/apagado). Se para
  al perder el foco y sigue al volver; se para al cerrar.
- **Windows: mandos HID genericos** (ni XInput ni Sony: mandos USB baratos, 8BitDo/Logitech en modo D...): ejes,
  botones y hat leidos con el descriptor HID (`hid.dll` cargada al vuelo), con la disposicion de DirectInput por
  defecto o un mapa del usuario en formato SDL (`CRAMION_GAMEPAD_HID_MAP`, una linea de `gamecontrollerdb.txt` vale).
  Familia `generic`, sin vibracion. `CRAMION_GAMEPAD_HID_GENERIC`: 0 apagado, 1 (por defecto) los que se dicen mando
  (uso HID 5), 2 tambien los joysticks (uso 4: volantes, palancas de vuelo).

## Archivos tocados

Nuevos:
- `CramionDM/src/GamepadHid.h`: mandos HID genericos sin Windows (rangos, hat, orden de ejes de SDL, mapa por
  defecto, mapas de SDL, lectura a `gamepad::State`). Lo prueba `CramionInputTests`.
- `NOTAS-V3-restos.md` (este archivo).

Modificados (bloques localizados, lo nuevo al final de structs y listas):
- `CramionCore/src/scripting/native/VisualScriptRuntime.cpp`: `Instance::macro_state`, `stateOf/findState/clearState`,
  CVar `script.vs.MacroStatePerCall`; todos los nodos con estado pasan por ahi.
- `CramionEditor/src/EditorHistory.h/.cpp`: `UndoHistory::absorb`, `UndoHistory::rewriteRecords`, CVar
  `editor.undo.AbsorbCells`; `forgetDestroyed`/`diffOrders` sacados de `diff` (mismo comportamiento).
- `CramionEditor/src/EditorBlueprint.cpp`: al mover/renombrar un Blueprint, `rewriteRecords` en cada pestana y en la
  abierta (con el mundo congelado de Play).
- `CramionEditor/src/EditorWorldPartition.cpp`, `EditorApp.h`: `measurePartitionSizes` (al guardar, al dar Play y
  boton), `absorb` al entrar/salir celdas.
- `CramionCore/include/CramionCore/world/WorldPartition.h`, `src/world/WorldPartition.cpp`: `auto_grid`,
  `auto_grid_ratio` (al final de `WorldPartition`), `PartitionObject::size` (al final), `gridForSize`, `measureRoot`,
  `gridOf` con la rejilla por tamano, cambio de `auto_grid` = rehacer celdas.
- `CramionCore/include/CramionCore/video/VideoFiles.h`, `src/video/VideoFiles.cpp`: CVar `video.StreamInsecure`,
  `checkStreamUrl`, `checkStreamAddresses`, `streamInsecureLevel`; `checkVideoUrl` la aplica a rtsp/rtmp.
- `CramionCore/src/net/NetCommon.h/.cpp`: `resolvesToPrivate`.
- `CramionCore/src/video/decoders/FfmpegDecoder.cpp`: `checkStreamAddresses` antes de abrir un directo.
- `CramionCore/CMakeLists.txt` (compartido): objetivo `cramion_ffmpeg_runtime` (solo con `CRAMION_WITH_FFMPEG`).
- `CMakeLists.txt` raiz (compartido): `CRAMION_FFMPEG_ANDROID_ROOT` y su paso al ExternalProject de Android.
- `cmake/PackageRelease.cmake`, `cmake/PackageReleaseLinux.cmake`: las bibliotecas de FFmpeg en el zip.
- `CramionEditor/src/AndroidBuild.h/.cpp`, `EditorExport.cpp`: `extra_libraries` (las `.so` junto a `libmain.so`).
- `CramionFX/include/CramionFX/vk/VulkanRenderer.h`, `src/vk/VulkanRenderer.cpp` (compartidos): `ActorMotion::tiny`
  (al final), sin `tiny_actors_`; `kDefaultCasterMargin`; `replaceWaitsWholeGpu` y las tres esperas; adopcion del
  atlas de lightmaps al empezar el frame y en la captura de sondas. Miembros nuevos al final de la clase.
- `CramionFX/src/vk/VulkanRendererLightmaps.cpp`, `VulkanRendererReflectionProbes.cpp`: subida sin esperar,
  `adoptLightmapAtlas`, `refreshLightmapSet`.
- `CramionFX/include/CramionFX/vk/LightmapAtlas.h`, `src/vk/LightmapAtlas.cpp`: VMA, movible, subida en un lote.
- `CramionFX/include/CramionFX/scene/ShadowCascades.h`: `kDefaultCasterMargin`.
- `CramionDM/include/CramionDM/Window.h`, `src/WindowAndroid.cpp`: vibracion en Android (antes, un stub que
  devolvia false).
- `CramionDM/src/Window.cpp`: mandos HID genericos (Windows).
- Pruebas: `CramionCore/tests/native/VisualScriptRuntimeTests.cpp`, `CramionEditor/tests/HistoryTests.cpp`,
  `CramionCore/tests/WorldPartitionTests.cpp`, `CramionCore/tests/VideoTests.cpp`, `CramionCore/tests/InputTests.cpp`.
- Manual (`docs-src`, sin regenerar `docs/manual`): `visual-scripting.html` (#funciones), `blueprints.html`
  (#bp-limites), `mundos-grandes.html` (#rejillas), `video.html` (#fuente, #exportar), `input-actions.html` (#mandos,
  seccion nueva), `cpp-cvars.html` (#otras, tabla nueva) y `gen_cpp_api.py` (la misma tabla, para que no se pierda al
  regenerar).

No se tocan Components.h, RenderSync.cpp, CoreApi.cpp, Script.h, Api.gen.h, PlayerMain.cpp, EditorApp.cpp ni shaders
(sin API de scripts nueva: no hace falta regenerar el SDK; sin shaders: CramionShaderTests no cambia).

## CVars y variables de entorno
- `script.vs.MacroStatePerCall` (bool, 1, guardada): estado de los nodos de macro por llamada.
- `editor.undo.AbsorbCells` (bool, 1, guardada): deshacer sin huellas del mundo entero al entrar/salir celdas.
- `video.StreamInsecure` (int 0..2, 1, guardada): adonde pueden ir rtsp:// y rtmp:// sin cifrar.
- `CRAMION_LIGHTMAP_SYNC=1`: subida de lightmaps con espera (como antes).
- `CRAMION_REPLACE_WAIT_IDLE=1`: `vkDeviceWaitIdle` al cambiar sombras locales, resolucion y filtrado (como antes).
- `CRAMION_GAMEPAD_HID_GENERIC` (0/1/2, 1): mandos HID genericos en Windows.
- `CRAMION_GAMEPAD_HID_MAP`: mapa de SDL para los mandos HID genericos.
- CMake: `CRAMION_FFMPEG_ANDROID_ROOT` (ruta, vacia).

(CramionFX no enlaza CramionCore: sus palancas de A/B son variables de entorno `CRAMION_*`, como las que ya habia.)

## API nueva
- `worldpart::WorldPartition::auto_grid`, `auto_grid_ratio`; `worldpart::PartitionObject::size` (campos
  serializados nuevos, al final; leer una escena de antes los deja en sus valores por defecto).
- `worldpart::WorldPartitionSystem::gridForSize`, `measureRoot`, `LocalBounds`.
- `video::checkStreamUrl`, `video::checkStreamAddresses`, `video::streamInsecureLevel`;
  `net::detail::resolvesToPrivate` (interna).
- `UndoHistory::absorb`, `UndoHistory::rewriteRecords` (editor).
- `gfx::LightmapAtlas::upload(device, set, UploadBatch&)`, movible; `ShadowCascades::kDefaultCasterMargin`.
- `dm::Window::setGamepadVibration` en Android (misma firma que en Windows/Linux).
- `dm::gamepad::hid::*` (interna, `CramionDM/src/GamepadHid.h`).
- Sin API de scripts nueva.

## Casos de waitIdle (punto 5)
Con `waitFramesInFlight()` (espera las fences de los 3 huecos, con tope, sin tomar los mutex de las colas):
1. `applyLocalShadowMaps` (sombras locales creadas o soltadas): los mapas y los sets de iluminacion/post solo los usan
   los command buffers de los frames.
2. `recreateRenderTargets` (otro tamano de render: ventana o presupuesto adaptativo): los destinos solo los usan los
   frames; las subidas sin espera de la cola de graficos son copias y barreras sin sets ni destinos; ImGui se graba
   dentro del frame; los contextos de FSR/DLSS solo en los frames.
3. `applyTextureFiltering` (otros samplers): ya esperaba a los trabajos de streaming de modelos (que crean sets con el
   sampler) antes; los sets de material son de los frames.

`applyShadowCache` ya no esperaba (cola de retirada). Se dejan con `waitIdle`:
- Fuera del juego o al cambiar de escena/ventana: `shutdown`, `clearModels` (cambio de escena), `releaseSurface`,
  `replaceWindow` y `recreateSwapchain` (la presentacion tambien usa la swapchain), `connectXrSession` (VR),
  `setBakedLighting` y `readSkyIrradianceSh` (horneados y lecturas a la CPU), `uploadColorLut` (otra LUT `.cube`) y
  `loadEnvironment`.
- En las pasadas, al crecer sus buffers o cambiar sus ajustes: `FluidPass` (`setSettings`, `uploadFrame`,
  `ensureTargets`), `FoliagePass::setInstances`, `VfxPass` (`placeSlot`, `ensureChannels`), `SpritePass::prepare`,
  `VoxelPass::setTextures`. No estaban en la lista del ROADMAP y cada una pide su propia cola de retirada (o buffers
  por hueco) probada en GPU: pendiente.

## Pruebas y resultado
Compilado con `v3-tanda/compila.sh` en `build-rm` (clang 23.1, Windows SDK 10.0.26100) y ejecutado con `v3-tanda/bajo.sh`
(silencio, prioridad baja), una suite cada vez:
- `CramionApiVisualScriptRuntimeTests`: 113 comprobaciones, 0 fallos. Nuevas: Do Once por llamada (A dos veces pasa
  una, B la suya), Gate con *Start Closed* de cada llamada (entrada de la macro) y, con
  `script.vs.MacroStatePerCall 0`, uno por objeto como antes.
- `CramionApiBlueprintTests`: 65 comprobaciones, 0 fallos (sin cambios en la suite: lo de siempre sigue).
- `CramionHistoryTests`: 123 comprobaciones, 0 fallos. Nuevas: `absorbCells` (solo las 2 entidades nuevas de 203; lo
  que entra y sale no es un paso; un cambio pendiente sigue pendiente con su paso solo; borrar lo que salio no es un
  paso; lo que entro se edita y se deshace; el texto de la instantanea es el del mundo; origen movido = sync; 100
  nuevas entre 10000) y `rewriteGraphPath` (3 registros reescritos, mundo congelado de Play con la ruta nueva, la
  ruta nueva no es un paso, deshacer y rehacer con la ruta nueva en otra pestana).
- `CramionWorldPartitionTests`: 113 de 113. Nueva: "Rejilla por tamano" (`gridForSize` con margen y rejillas de
  etiqueta, `measureRoot` con escala e hijos, reparto en Play, `auto_grid` apagado = como antes, guardado y vuelta).
- `CramionInputTests`: 65/65. Nueva: "Mandos HID genericos" (signo de 8 y 12 bits, maximo de 16 bits escrito como -1,
  normalizar ejes, hat de 8/4 posiciones y de 1 a 8, orden de ejes de SDL, mapa por defecto con Z/Rz, con Rx/Ry y Z
  partido, con Acelerador/Freno, mapa de SDL con lo desconocido ignorado).
- `CramionVideoTests`: 81/81. Nueva: "16. Politica de rtsp:// y rtmp:// sin cifrar" (niveles 0/1/2, IPv4/IPv6 con
  usuario y puerto, rtsps/rtmps, nombres al conectar, `resolvesToPrivate` solo con `localhost` e IP escritas: sin
  consultas a servidores reales, nivel 2 solo con trucos).
- Android (no se compila aqui: `build-rm` no compila los objetivos de Android): `WindowAndroid.cpp`, `NetCommon.cpp` y
  `VideoFiles.cpp` revisados con el clang del NDK 30 (`-fsyntax-only -Wall -Wextra`, aarch64 y armv7a, API 26): sin
  errores ni avisos.
- `CramionEditor` (con `EditorBlueprint.cpp`, `EditorWorldPartition.cpp`, `EditorExport.cpp` y `AndroidBuild.cpp`):
  compila y enlaza. `CramionAndroidBuildTests` (lentos): 56 comprobaciones, 0 fallos, con un APK de verdad (aapt2,
  zipalign, firma; sin .so de FFmpeg, como siempre).
- Avisos: los de `getenv` y `-Wmissing-field-initializers` de `VisualScriptRuntime.cpp` ya estaban (mismos en la
  compilacion de la base).
- No se ejecuta el editor, Play, CramionPlayer ni nada con ventana o GPU. La referencia de componentes generada
  (`componentes-*.html`, `cramion_docgen`) no se regenera aqui: ya iba por detras de la reflexion en main (le faltan
  las rejillas, capas y dependencias del World Partition); los campos nuevos tienen su descripcion en la reflexion y
  saldran al regenerarla.

## Lo que falta y por que
- **GameInput** (Windows): `GameInput.h` esta en el SDK 10.0.26100 (v0), pero sin un mando que solo vaya por
  GameInput ni forma de probarlo aqui; los mandos XInput, Sony y HID genericos ya cubren lo comun. Pendiente.
- **Linux `WindowX11.cpp`** (mandos): no hay cabeceras de X11 en el WSL de esta maquina para compilarlo; no se toca.
- **`FfmpegDecoder.cpp`**: no se compila aqui (sin FFmpeg instalado); el cambio es una llamada a
  `checkStreamAddresses` (probada en `CramionVideoTests`). Compilar con `-DCRAMION_WITH_FFMPEG=ON`.
- El paso de FFmpeg al ExternalProject de Android y la copia de sus `.so` al APK no se probaron con un FFmpeg real
  para Android (no hay uno compilado aqui).
- Nada de lo de render se probo en GPU (regla de la tanda): ver abajo.

## Riesgos
- Lightmaps: 1-2 frames sin lightmaps (luz dinamica) al cargar o rehornear, mientras sube el atlas. Si se ve un
  parpadeo molesto, `CRAMION_LIGHTMAP_SYNC=1`.
- waitIdle -> waitFramesInFlight: si algo fuera de los frames usara esos recursos (no se encontro nada), seria un
  error de validacion o un cuelgue al cambiar la resolucion/las sombras/el filtrado. `CRAMION_REPLACE_WAIT_IDLE=1`.
- Mandos HID genericos: un dispositivo que se dice mando (uso 5) pero no lo es del todo (algunos volantes) daria ejes
  en reposo fuera del centro; `CRAMION_GAMEPAD_HID_GENERIC=0` lo apaga. Un mando que tambien sale por XInput sin "IG_"
  en el nombre se veria dos veces.
- Macros: un grafo que contara con que el Do Once de una macro fuera compartido entre llamadas cambia de
  comportamiento (como en Unreal ahora); `script.vs.MacroStatePerCall 0` vuelve a lo de antes.
- `rtsp://` y `rtmp://` sin cifrar (solo motores compilados con `CRAMION_WITH_FFMPEG`): en main iban a cualquier
  sitio; ahora, con el nivel por defecto (1), una direccion publica no se abre (como `http://`, que solo va a este
  PC). El nivel 2 pide trucos, asi que un juego exportado que usara una camara publica sin cifrar tiene que pasar a
  `rtsps://`/`rtmps://`. Lo pide el ROADMAP; queda por decidir si el 2 debe poder guardarse sin trucos.
- Rejilla por tamano (solo si se enciende): medir anade `PartitionObject` a las raices que no lo tenian (en
  instancias de prefab, un componente anadido como cambio propio).
- `absorb`: lo que cambie mientras entran celdas sin ser un paso se apunta en el siguiente paso (como un `sync`
  aplazado); con `editor.undo.AbsorbCells 0`, como antes. Lo que se ahorra son las huellas de los componentes de
  todo el mundo; rehacer la lista de entidades y el orden de los hijos sigue siendo lineal: en la prueba (entidades
  con pocos componentes, en una maquina cargada con otras compilaciones) absorber 100 entre 10000 tarda 3,1-3,7 ms
  frente a 4,6-12,9 ms de un `sync` (dos ejecuciones; tiempos con mucho ruido); la diferencia crece con
  los componentes por entidad (escenas reales). Medir en el editor con una escena grande.

## Para probar a mano (GPU / editor)
1. Escena con lightmaps horneados: abrir, dar Play, rehornear; que no falten lightmaps mas de un par de frames, sin
   errores de validacion. Repetir con `CRAMION_LIGHTMAP_SYNC=1`.
2. Cambiar en pleno juego las sombras locales (calidad), la resolucion (ventana y presupuesto adaptativo) y el
   filtrado de texturas, con streaming de terreno en marcha: sin tirones largos ni errores de validacion.
3. Una multitud de actores lejanos entrando y saliendo de la escena: que lo diminuto no parpadee.
4. Blueprint con una macro con Do Once llamada desde dos nodos: cada llamada dispara una vez. Renombrar el Blueprint
   con dos pestanas abiertas y deshacer en ambas.
5. World Partition con miles de objetos y *Regiones cargadas*: moverse sin tirones por las huellas; deshacer.
   Encender *Rejilla por tamano*, *Medir tamanos ahora*, guardar y comprobar las rejillas en el juego exportado.
6. Mando generico USB en Windows (y un mapa con `CRAMION_GAMEPAD_HID_MAP`); mando Bluetooth en Android con
   vibracion (`Input::setGamepadVibration(1, 1, 0.5)`).
7. Con `CRAMION_WITH_FFMPEG=ON`: que las DLL esten junto al editor y al juego exportado; una camara `rtsp://` de la
   red local (pasa) y una IP publica (no pasa con el nivel 1).
8. Abrir una escena con lightmaps (y dar Play) sin mover la camara: la sonda de la camara sale con lightmaps. Hornear
   la luz y justo despues las Reflection Probes (boton o `bake_reflection_probes` por MCP): los cubos con lightmaps.

## Revision (06/12)

Revision independiente de `main...v3-restos`. La primera revision se corto el 04/12 con cambios a medias sin commit:
se revisaron uno a uno, se terminaron (todos iban bien encaminados), se compilaron y van en el primer commit de la
revision (a220405).

### Cobertura de lo pedido
1. Blueprints: estado de macro por llamada (`script.vs.MacroStatePerCall`) y deshacer al renombrar en todas las
   pestanas: hechos.
2. World Partition: rejilla por tamano (apagada por defecto) y `UndoHistory::absorb` (`editor.undo.AbsorbCells`):
   hechos.
3. FFmpeg: bibliotecas junto al editor, en el zip y en cada juego; ExternalProject de Android y `.so` en el APK;
   politica de dominio de `rtsp://`/`rtmp://`: hechos (sin un FFmpeg real aqui con que probarlos).
4. `tiny_actors_` por identidad, `kDefaultCasterMargin` y `LightmapAtlas` con VMA y subida sin esperar: hechos (la
   subida sin esperar tenia un fallo con las sondas, arreglado abajo).
5. `waitIdle`: tres sustituidos (con palanca) y los demas justificados en "Casos de waitIdle": hecho.
6. Mandos: vibracion en Android y HID genericos en Windows, hechos. GameInput no (pendiente, abajo).
   `WindowX11.cpp` no compila en esta maquina (sin cabeceras de X11), y lo pedido era tocarlo solo si compilaba.

### Arreglado en la revision
- **Sondas de reflexion sin lightmaps** (fallo real, visto en el codigo). Mientras el atlas sube sin esperar (1-2
  frames despues de cargar u hornear), `lightmaps_uploaded_` es false. La sonda de la camara podia capturarse en ese
  rato sin lightmaps (por ejemplo, la primera captura al abrir una escena o al dar Play) y, como la firma de la luz
  no cambia cuando llega el atlas, se quedaba asi hasta mover la camara o cambiar una luz. Peor aun: hornear las
  Reflection Probes justo despues de hornear la luz (el boton o `bake_reflection_probes` por MCP) guardaba en el
  `.crrefl` cubos sin lightmaps. Ahora `probeCaptureDue` no empieza ni sigue una captura con el atlas pendiente, y
  `bakeReflectionCube` adopta el atlas despues de su `waitIdle` (la subida ya ha terminado). Archivos:
  `VulkanRenderer.cpp` y `VulkanRendererReflectionProbes.cpp` (commit 12a58eb).
- Lo que dejo a medias la revision cortada, terminado:
  - **Vibracion en Android sin pasar por Java en cada frame**: `applyPadRumble` recuerda lo ultimo que mando (mando,
    fuerza, sin tiempo). Si un juego vuelve a pedir lo mismo (por ejemplo, en cada frame), no llama otra vez a Java
    ni al servicio de vibracion. Lo repite a los 5 minutos para que la vibracion sin tiempo (10 minutos) no se corte.
    Si otro mando pasa a ser el ultimo, el de antes se para. Archivos: `Window.h` (miembros al final) y
    `WindowAndroid.cpp`.
  - **Mandos de Xbox repetidos**: los mandos HID genericos de Microsoft (045E) y el mando virtual de Steam
    (28DE:11FF) con uso 5 se dejan a XInput, si esta cargado, aunque su ruta no diga "IG_" (un Xbox por Bluetooth
    LE). Antes se veian dos veces. Los joysticks (uso 4) se siguen leyendo. Archivo: `Window.cpp`.
  - **Android sin FFmpeg**: el ExternalProject recibe siempre `-DCRAMION_WITH_FFMPEG` (OFF por defecto). Antes, la
    cache de `build-android*` se quedaba con ON despues de apagarlo en el padre. Archivo: `CMakeLists.txt` raiz.
  - **Licencia de FFmpeg (LGPL) junto a sus bibliotecas**: la exportacion de Windows y la de Linux copian
    `ffmpeg-LICENSE.txt` junto al juego (la de al lado del editor o la de `licencias/` del zip), y el tar de Linux
    la incluye. Archivos: `EditorExport.cpp` y `PackageReleaseLinux.cmake`.
  - **Prueba de `extra_libraries`** en `CramionAndroidBuildTests`, con un APK de verdad: la `.so` extra entra en
    `lib/arm64-v8a/`; la de una ABI que no va y una segunda `libmain.so` se quedan fuera.
- Manual (`input-actions.html#mandos`): la vibracion en Android necesita el permiso de vibrar (*Vibrar* en
  Configuraciones de compilacion > Android, marcada por defecto). Sin el, la llamada falla sin cerrar el juego: la
  excepcion de Java se limpia.

### Revisado y correcto (sin cambios)
- **Macros**: la clave es la cadena de `macro.call` en marcha, con ids de nodo que no cambian, asi que el estado no
  crece con el tiempo. Recompilar olvida lo de los nodos y llamadas que cambiaron. Con la CVar a 0, se comporta como
  antes.
- **`absorb` y `rewriteRecords`**: dejan al dia las huellas y los registros. Las pruebas miran recuentos, no
  tiempos: los tiempos solo se imprimen, asi que no fallan con la maquina cargada.
- **Rejilla por tamano**: apagada, todo funciona como antes. Los campos nuevos van al final, asi que las escenas,
  los prefabs, los `.crdata` y los mundos de antes se leen igual.
- **`rtsp://` y `rtmp://`**: la misma politica que `ws://`, con el DNS en el hilo del decodificador. La llamada nueva
  de `FfmpegDecoder.cpp` se reviso a mano (nombres, espacio de nombres, firma; el contexto sin abrir lo libera
  `avformat_close_input` en el destructor), pero aqui no se puede compilar.
- **Render**: todas las grabaciones de dibujo van con las fences de frame, tambien las del hueco de la sonda, asi
  que `waitFramesInFlight` cubre lo que cubria `waitIdle` para esos recursos. Los envios asincronos son copias y
  barreras; el acquire de la cola de transferencia va en el mismo lote que su fence. El atlas se mueve sin liberarse
  dos veces, el viejo va a la cola de retirada y cada hueco reescribe su set despues de su fence. RenderSync asigna
  los lightmaps por registro y no depende de que el atlas haya llegado.
- **Mandos HID**: la logica pura esta probada. `hid.dll` se carga al vuelo y sin mandos no cuesta nada.

### Hallazgos menores que se dejan
- *Medir tamanos ahora* no marca la escena como cambiada. No se pierde nada: se vuelve a medir al guardar y al dar
  Play.
- Las `.so` de FFmpeg que queden en `android/<abi>/` de una compilacion anterior con FFmpeg siguen entrando en el APK
  aunque se apague la opcion. Lo mismo pasa con sus DLL junto al editor, que siguen yendo con cada juego. Solo afecta
  al tamano; se borran a mano al apagar la opcion.
- En Linux, `copy_if_different` copia `libav*.so`, `.so.N` y `.so.N.M` como archivos enteros, no como enlaces: el tar
  ocupa el triple, pero funciona.
- Con un nombre en `rtsp://`, la politica lo resuelve y FFmpeg lo vuelve a resolver al conectar, asi que un DNS que
  cambie entre las dos consultas pasaria. Es una politica de uso, como la de `ws://`, no una barrera de seguridad.
- Una rejilla cuya etiqueta tiene espacios alrededor no la usa nadie, ni por etiqueta ni por tamano.
- En la ventana de iluminacion, "Los datos no son validos" puede verse un instante mientras sube el atlas (si el
  horneado solo tiene lightmaps). Es solo cosmetico.

### Pruebas de la revision
Compilado con `v3-tanda/compila.sh` en `build-rm` y ejecutado con `v3-tanda/bajo.sh` (ctest, una suite cada vez),
con el codigo final de la revision:
- `CramionEditor` y `CramionAndroidBuildTests` compilan y enlazan (con `CramionFX`, `CramionDM` y `CramionCore` al
  dia). No hay avisos nuevos: los que salen son de archivos que el bloque no toca.
- `CramionAndroidBuildTests`: 57 comprobaciones, 0 fallos (una mas que antes, la de `extra_libraries`), con un APK
  de verdad.
- `CramionApiVisualScriptRuntimeTests`: 113 comprobaciones, 0 fallos. `CramionApiBlueprintTests`: 65, 0 fallos.
- `CramionHistoryTests`: 123 comprobaciones, 0 fallos (absorber 100 entre 10000: 3,42 ms; `sync` con todas las
  huellas: 5,47 ms; solo se imprimen).
- `CramionWorldPartitionTests` 113/113, `CramionInputTests` 65/65 y `CramionVideoTests` 81/81.
- `WindowAndroid.cpp` con el clang del NDK 30 (`-fsyntax-only -Wall -Wextra`, aarch64 y armv7a, API 26): sin errores
  ni avisos.
- No se uso nada con GPU, ventana ni mando (reglas de la tanda).

### Lo que sigue pendiente (y por que)
- **GameInput** (Windows): sin un mando que solo vaya por GameInput ni forma de probarlo aqui. Sus callbacks llegan
  en otros hilos y los mandos saldrian repetidos con XInput, asi que no conviene escribirlo a ciegas.
- **`WindowX11.cpp`**: no hay cabeceras de X11 en esta maquina.
- **`FfmpegDecoder.cpp` y FFmpeg en Android**: no hay un FFmpeg con cabeceras aqui (el de winget solo trae los
  ejecutables) y descargar uno esta prohibido en la tanda. Hay que compilar con `-DCRAMION_WITH_FFMPEG=ON` al
  integrar.
- **GPU y editor** (reglas de la tanda): la lista "Para probar a mano" de arriba, con el punto 8 nuevo (sondas y
  lightmaps).
- **Al integrar**: copiar la entrada al CHANGELOG, regenerar `docs/manual` y la referencia de componentes.
