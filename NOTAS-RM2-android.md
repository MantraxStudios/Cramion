# NOTAS RM2-android (segunda tanda del ROADMAP, bloque Android)

Rama `rm2-android` (worktree `Cramion-rm2-android`), sobre main dd0e5ca (2.8.0). Sigue lo que dejo pendiente la
primera tanda (`rm-android`, ver `NOTAS-RM-android.md` en esa rama): que el presupuesto de RAM suelte de verdad,
avisos de memoria al momento (tambien en segundo plano), el servidor de los informes de cierre con el permiso del
jugador, y ASTC/ETC2 para lo que no pasa por los modelos. La tanda anterior a esta se corto el 18/11 a medias
(commit 5b814f4, sin compilar): aqui se reviso entera, se arreglo lo que estaba mal y se termino.

## Entrada para CHANGELOG.md

### Android: memoria, informes de cierre y texturas de movil (RM2)
- **El presupuesto de RAM suelta de verdad** (`platform/MemoryPressure.h`): clientes de RAM (`memory::addRamClient`, `RamClientScope`) que cuentan en la misma cifra y sueltan antes que el AssetManager. RenderSync deja de guardar el asset (`loaded_`) de los modelos sin instancias (`releaseUnusedModels`; antes el AssetManager no podia soltarlos nunca) y la escena cuenta sus mallas y texturas en la cifra y en el presupuesto (`sceneModelBytes`: la geometria que comparten las variantes de material cuenta una vez). `AssetManager::enforceRamBudget(min_idle_ms, outside_bytes)`; `AssetRamStats` con `scene_bytes`/`other_bytes`.
- **Avisos de memoria baja: mas cosas que soltar**: las texturas en la RAM de los modelos de la escena sin instancias y fuera de la GPU (`RenderSync::releaseIdleTextures`, ya, sin esperar los 30 s de `render.streaming.CpuReleaseSeconds`; 5 s en la pasada del presupuesto), el audio decodificado de los sonidos parados (`AudioSystem::releaseIdleVoices`, `decodedBytes`), las texturas de los sprites sin dibujar (aviso bajo) y la cache de pipelines de Vulkan (aviso critico: a disco y vacia, si no hay subidas en segundo plano en marcha; al guardarla despues se junta con la del disco).
- **`onTrimMemory` al momento en Android sin GameActivity**: el reproductor carga en memoria una clase de Java (`org.cramion.MemoryCallbacks`, dex de 1 KB incrustado, `InMemoryDexClassLoader` + `RegisterNatives` + `registerComponentCallbacks`) que pasa los avisos al motor; el sondeo cada 2 s queda de respaldo (CVar `memory.TrimCallbacks`). **Tambien en segundo plano**: el aviso despierta al hilo del juego (`ALooper_wake`) y `dm::Window::setBackgroundHandler` lo atiende dentro de `pumpEvents` sin volver al bucle (no se dibuja nada sin superficie); antes se atendian al volver a la app, cuando el sistema ya habia decidido a quien cerrar.
- **Informes de cierre: servidor y permiso del jugador**: `web-api/cramion_api.py` los recibe por proyecto (`POST /api/crash/<proyecto>?key=`; crear proyecto con clave, listar, leer, borrar, clave nueva y borrar proyecto), a disco, con limites de tamano (768 KB por peticion, 512 KB de informe), 20 por hora por IP y proyecto y 500 informes o 64 MB por proyecto; la IP no se guarda; `python3 cramion_api.py selftest`. En el juego exportado no se envia nada sin permiso: dialogo al arrancar tras un cierre (Enviar, Siempre, No, Nunca; `Crashes/<juego>.consent`) y API de scripts `Game.crashReportsEnabled`, `Game.crashReportConsent`, `Game.setCrashReportConsent`. Antes de enviarlo se quitan la carpeta y el nombre del usuario de las rutas (`crash::anonymizeReport`). Sin direccion (por defecto) no cambia nada.
- **ASTC/ETC2 tambien fuera de los modelos**: el exportador convierte las imagenes que nombran escenas, prefabs y scripts (interfaz, sprites, efectos) con su propia clave (`asset::mobileImageKey`, `prepareMobileExportImage`) solo si no pierden nitidez (PSNR premultiplicado >= 40 dB, como la interfaz en BC7; si no, RGBA8 y la cache lo apunta); el juego las sube tal cual en la interfaz (`ImGuiLayer`), los sprites (`SpritePass`, salvo los de filtro de punto) y los efectos (`VfxPass`). Las capas del terreno pasan a ETC2 en el propio movil la primera vez (en segundo plano, cache en los datos de la app, solo el color, PSNR >= 30 dB por capa) y se usan desde el arranque siguiente. Los decals siguen en RGBA8 (su atlas lo llena la GPU con blits).
- Pruebas: `CramionRamCrashTests` (clientes de RAM, cifra de la escena con variantes, texturas soltadas con un aviso, `releaseUnusedModels` con `RenderSync::sync` de verdad sin GPU, audio decodificado, permiso del jugador, anonimizado), `CramionMobileTextureTests` (imagenes sueltas, control de nitidez, capas del terreno en ETC2 con su tope) y `CramionApiCoreApiTests` (el permiso desde los scripts). `web-api`: `selftest` de informes (29 comprobaciones).

## Archivos tocados

Motor (CramionCore):
- `include/CramionCore/platform/MemoryPressure.h`, `src/platform/MemoryPressure.cpp`: clientes de RAM, `tickAssetRam` con los clientes (solo copia la lista cuando mide o hay aviso), cifra de la escena y de lo demas.
- `include/CramionCore/asset/AssetManager.h`, `src/asset/AssetManager.cpp`: `modelDataBytes`, `enforceRamBudget(min_idle_ms, outside_bytes)`, `AssetRamStats::scene_bytes/other_bytes/total()`.
- `include/CramionCore/ecs/RenderSync.h`, `src/ecs/RenderSync.cpp`: `releaseUnusedModels`, `sceneModelBytes`, `releaseIdleTextures`, `modelAsset` con lo soltado; el bucle de `releaseIdleModelMemory` pasa a una funcion comun (`releaseModelTextures`) sin cambiar lo que hace.
- `include/CramionCore/audio/Audio.h`, `src/audio/Audio.cpp`: `releaseIdleVoices`, `decodedBytes`.
- `include/CramionCore/platform/CrashUpload.h`, `src/platform/CrashUpload.cpp`: permiso del jugador (archivo + en memoria), `clearQueue`, `anonymizeReport`.
- `src/scripting/native/CoreApi.cpp`: `Game.crashReportsEnabled/crashReportConsent/setCrashReportConsent`.
- `sdk/cramion/Api.gen.h` (regenerado con `cramion_sdkgen`).
- `tests/RamCrashTests.cpp`, `tests/MobileTextureTests.cpp`, `tests/native/CoreApiTests.cpp`.

Render (CramionFX):
- `include/CramionFX/asset/MobileTextures.h`, `src/asset/MobileTextures.cpp`: imagenes sueltas (clave, exportar con control de nitidez, cargar), `mobileTextureFormats`, `compressEtc2Layers` (con tope de PSNR), `kMinMobileLayerPsnr`.
- `include/CramionFX/asset/TextureCompression.h`, `src/asset/TextureCompression.cpp`: `setUserTextureCacheFolder` (fuera de Windows).
- `include/CramionFX/vk/VulkanTexture.h`, `src/vk/VulkanTexture.cpp`: `createCompressed` con ASTC/ETC2 sin exigir BC, `mobileTextureVkFormat`, `createMobileTexture`.
- `include/CramionFX/vk/SpritePass.h`, `src/vk/SpritePass.cpp`: texturas de movil (no las de filtro de punto), `trimTextures(device, drawing)` en memoria baja.
- `src/vk/VfxPass.cpp`: texturas de movil.
- `include/CramionFX/vk/TerrainPass.h`, `src/vk/TerrainPass.cpp`: capas en ETC2 en el movil.
- `include/CramionFX/vk/VulkanDevice.h`, `src/vk/VulkanDevice.cpp`: `trimPipelineCache`, guardar juntando con la del disco.
- `include/CramionFX/vk/VulkanRenderer.h`, `src/vk/VulkanRenderer.cpp`: `trimSpriteTextures`, `trimPipelineCache`, `createUiTextureCompressed` con ASTC/ETC2.

Ventana (CramionDM):
- `include/CramionDM/Window.h`, `src/WindowAndroid.cpp`: `setBackgroundHandler`, `wakeForBackgroundWork`; `pumpEvents` atiende el trabajo de fondo sin volver al bucle.

Reproductor y editor (CramionEditor):
- `player/PlayerMain.cpp`: clientes de RAM (escena, audio, render), manejador de segundo plano (Android), callbacks de memoria, dialogo de permiso, cache de usuario de texturas (Android), cifra de la escena en `[Rendimiento]`.
- `player/AndroidSupport.cpp`, `player/AndroidSupport.h`, `player/AndroidMemoryDex.inc`, `player/android/org/cramion/MemoryCallbacks.java`, `player/android/build_dex.sh`: callbacks de memoria por JNI.
- `src/EditorExport.cpp`: imagenes sueltas en ASTC/ETC2 (con el control de nitidez y su registro), `referencedImages` sacada a una funcion.
- `src/ImGuiLayer.cpp`, `src/ImGuiLayer.h`: imagenes de la interfaz en ASTC/ETC2 (y si no se pueden subir, la imagen).
- `src/EditorBuildConfigs.cpp`, `src/EditorAndroidBuild.cpp`: textos de ayuda.

Otros: `web-api/cramion_api.py`, `web-api/test_api.py`, `docs-src/pages.json`, `docs-src/pages/exportar.html`, `docs-src/pages/cpp-game.html` (regenerada), `docs-src/pages/memoria.html` (nueva), `docs-src/pages/informes-de-cierre.html` (nueva), `.gitignore` (`.logs/`).

## CVars

| CVar | Por defecto | Que hace |
|---|---|---|
| `memory.TrimCallbacks` (Saved) | true | Android: recibir onTrimMemory/onLowMemory al momento (clase Java en memoria), tambien en segundo plano. Apagada: sondeo cada 2 s como antes. |
| `memory.AssetRamBudgetMB`, `memory.AssetRamBudgetAuto`, `memory.TrimOnPressure` | 0, false, true | Las de la primera tanda (sin cambios de valor). |
| `render.streaming.ReleaseCpuTextures`, `render.streaming.CpuReleaseSeconds` | true, 30 | Las de antes; ahora tambien mandan sobre lo que se suelta con un aviso (apagada: nada). |
| `render.MobileTextures` | true | La de la primera tanda; ahora tambien manda sobre las imagenes sueltas y las capas del terreno en ETC2 (apagada: RGBA8 como antes). |

No hay CVars nuevas en esta tanda salvo `memory.TrimCallbacks` (de la tanda cortada). En el PC no cambia nada con los
valores por defecto: los avisos del sistema solo llegan en Android y las texturas de movil solo con un paquete de
Android que las traiga.

## API

- C++ del motor: `memory::RamClient`, `addRamClient`, `removeRamClient`, `RamClientScope`; `AssetManager::modelDataBytes`, `enforceRamBudget(min_idle_ms, outside_bytes)`; `RenderSync::sceneModelBytes`, `releaseUnusedModels`, `releaseIdleTextures`, `modelAsset`; `AudioSystem::releaseIdleVoices`, `decodedBytes`; `crash::Consent`, `readConsent`, `writeConsent`, `setPlayerConsentStore`, `playerCrashReportsEnabled`, `playerConsent`, `setPlayerConsent`, `clearQueue`, `anonymizeReport`; `asset::mobileImageKey`, `prepareMobileExportImage`, `loadMobileImage`, `mobileTextureFormats`, `compressEtc2Layers`, `kMinMobileLayerPsnr`, `setUserTextureCacheFolder`; `gfx::mobileTextureVkFormat`, `createMobileTexture`; `VulkanRenderer::trimSpriteTextures`, `trimPipelineCache`; `VulkanDevice::trimPipelineCache`; `dm::Window::setBackgroundHandler`, `wakeForBackgroundWork` (Android).
- Scripts: `Game.crashReportsEnabled()`, `Game.crashReportConsent()` (0 preguntar, 1 siempre, 2 nunca), `Game.setCrashReportConsent(permiso)`. SDK regenerado.
- web-api: `POST/GET /api/crash-projects`, `POST /api/crash-projects/<p>/key`, `DELETE /api/crash-projects/<p>`, `POST /api/crash/<p>?key=`, `GET /api/crash/<p>/reports`, `GET/DELETE /api/crash/<p>/reports/<id>`.

## Pruebas y resultados

Todas con `bajo.sh` (prioridad baja, en silencio), una detras de otra, sin GPU ni ventanas.

| Prueba | Resultado | Que cubre de este bloque |
|---|---|---|
| `CramionRamCrashTests` | TODO OK (79; 87 tras la revision) | Cifra de la escena con variantes (geometria compartida una vez, medir no separa la copia), `releaseIdleTextures` (espera, texturas perezosas con nombre y ruta, las que no tienen archivo y las que se dibujan se quedan, CVar apagada), permiso en memoria (no relee el archivo; "preguntar" borra lo guardado), `anonymizeReport` (carpeta a `~`, nombre a `<usuario>`, mayusculas y barras de los dos tipos) y el envio de verdad sin la carpeta del usuario. Lo de la primera tanda sigue pasando. |
| `CramionMobileTextureTests` | TODO OK (65) | Imagenes sueltas: interfaz nitida en ETC2/ASTC (PSNR >= 40 dB), ruido rechazado en los dos formatos (13,6 y 19,4 dB) y apuntado en la cache (la segunda vez ni se mide); capas del terreno: dos capas de 32 con 6 mips, una de ruido rechaza el array (13,8 dB), sin tope se comprime, parar a medias. Informativo: un degradado fuerte en ETC2 da 33,9 dB. |
| `CramionApiCoreApiTests` | 164 comprobaciones, 0 fallos (5 nuevas) | `Game.crashReportsEnabled/crashReportConsent/setCrashReportConsent` (sin reproductor, con almacen, recorte del valor, preguntar). |
| `CramionTextureTests` | TODO OK (17) | Sin cambios de comportamiento en las texturas del PC (BC7, cache portable). |
| `CramionScriptingTests` | 40 comprobaciones, 0 fallos | Los scripts siguen igual. |
| `web-api`: `python cramion_api.py selftest` | OK (29) | Informes: clave, cabecera, tamanos, limite por hora, la IP no se guarda, tope de bytes, clave nueva, borrar proyecto. |
| `web-api`: `python test_api.py` | OK | La API entera (llama tambien al selftest de informes). |

Compilacion (`compila.sh`, `build-rm`): CramionEditor, CramionPlayer, `cramion_sdkgen` y las pruebas, sin avisos nuevos
(los que salen ya estaban en main). SDK regenerado: solo las tres funciones de `Game`.

Android (`compila.sh build-rm <objetivo>`, uno detras de otro):
- `cramion_android_arm64-v8a`: OK (658 pasos, `libmain.so` enlazada; compila `WindowAndroid.cpp`, `AndroidSupport.cpp` y
  el bloque de Android de `PlayerMain.cpp`). Sin avisos nuevos.
- `cramion_android_armeabi-v7a`: OK (658 pasos, `libmain.so` enlazada). Sin avisos nuevos. (El fallo de `evictUnused`
  que se vio el 18/11 en v7a era de la tanda cortada a medias: ya no sale.)

## Revision de lo que dejo la tanda cortada (5b814f4)

Bien encaminado y se queda (revisado, compilado y con pruebas): los clientes de RAM de MemoryPressure, `releaseUnusedModels`,
`enforceRamBudget(min_idle_ms, outside_bytes)`, el audio decodificado, la clase Java en memoria para onTrimMemory
(dex incrustado, sin GameActivity), la cache de pipelines (guardar juntando con la del disco), el permiso del jugador
(archivo `.consent` + dialogo), el servidor de informes de web-api y las imagenes sueltas en ASTC/ETC2 del exportador y
del juego.

Mal o a medias, y como quedo:
- `RenderSync::sceneModelBytes` no contaba las variantes de material (sus texturas son copias: RAM real sin contar).
  Ahora cuenta la geometria compartida una vez (por la direccion del buffer de `core::SharedVector`, con referencias
  const para no separar la copia al medir) y las texturas de todas. Prueba nueva.
- Con un aviso de memoria no se soltaban las texturas en la RAM de los modelos de la escena (solo a los 30 s, de 4 en
  4): `RenderSync::releaseIdleTextures` (ya con un aviso; 5 s en la pasada del presupuesto), con el mismo bucle que
  `releaseIdleModelMemory` (sacado a una funcion comun). Pruebas nuevas.
- Las texturas de los sprites con un aviso: se pedia soltarlas en el siguiente `prepare`, que no se llama si no hay
  sprites que dibujar (justo cuando sobran todas): no se soltaba nada. Ahora `SpritePass::trimTextures(device, drawing)`
  las suelta ya, tras esperar a la GPU (como la recarga de imagenes del editor).
- `tickAssetRam` copiaba la lista de clientes (con sus `std::function`) en cada frame: ahora solo al medir (una vez por
  segundo, con un aviso o forzado).
- En segundo plano los avisos llegaban (al momento, por JNI) pero se atendian al volver a la app: `pumpEvents` espera
  dentro sin volver al bucle. Ahora el aviso despierta al hilo del juego (`ALooper_wake`) y
  `dm::Window::setBackgroundHandler` lo atiende alli (punto 4 del bloque).
- El permiso se leia del disco cada vez: ahora en memoria (`playerConsent`) y lo cambia `setPlayerConsent` (el dialogo
  y los scripts); si un script lo decide con el dialogo abierto, el dialogo se cierra (y "siempre" envia la cola).
- El dialogo promete "sin datos personales" pero el informe llevaba rutas con la carpeta y el nombre del usuario:
  `crash::anonymizeReport` las quita antes de enviar. El servidor guardaba la IP de cada informe: ya no (solo la usa
  el limite por hora). Faltaba poder cambiar la clave (va dentro del juego) y borrar un proyecto, y un tope de bytes
  por proyecto (64 MB, ademas de los 500 informes).
- Imagenes sueltas en ASTC/ETC2 sin control de calidad: el ETC2 de Cramion solo usa los modos de ETC1 y la interfaz
  (texto, bordes finos) o el pixel art salian borrosos. Ahora solo si el PSNR premultiplicado es >= 40 dB (como la
  interfaz en BC7); si no, RGBA8 (la cache lo apunta para no volver a probar y la exportacion lo dice en el registro).
  Los sprites de filtro de punto no usan nunca la version de movil. Las capas del terreno, con un tope de 30 dB.
- La interfaz del editor/juego (`ImGuiLayer`): si la version de movil no se podia subir, la miniatura se quedaba
  vacia: ahora vuelve a la imagen (`Thumbnail::no_mobile`).

## Pendiente y por que

- **Decals en ASTC/ETC2**: su atlas (`DecalAtlas`) es un array RGBA8 que llena la GPU con blits desde cada imagen; para
  comprimirlo haria falta copiar bloques ya comprimidos (mismo formato y tamano en todas las capas) o un array por
  formato. Se quedan en RGBA8.
- **Modos T, H y planar de ETC2**: el compresor de Cramion solo usa los de ETC1 (individual y diferencial): ~33-38 dB en
  texturas naturales, peor en degradados suaves y bordes finos. Por eso los controles de nitidez (40 dB la interfaz,
  30 dB las capas del terreno) y por eso ASTC va primero. Hacer los otros tres modos es un trabajo aparte.
- **Normales del terreno en el movil**: siguen en RGBA8 (en ETC2 RGBA perdian demasiado); lo suyo seria EAC RG11, que
  el motor no tiene.
- **Capas del terreno en ASTC**: en el movil solo se hace ETC2 (comprimir ASTC en el aparato es mucho mas lento). Las
  capas no se exportan ya comprimidas porque se componen en el juego (tamano y mezcla de cada terreno).
- **Overlay de RAM en el editor**: la cifra se ve en el registro, en Insights y en `[Rendimiento]`; no hay un panel
  propio en el editor (no se pidio en este bloque).
- **Panel web de los informes**: el servidor tiene la API (crear, listar, leer, borrar, clave nueva); la pagina para
  verlos desde el navegador (`docs/store/panel.html`) no se hizo: el bloque pedia el servidor, y la web se publica
  aparte. Hasta entonces, con la API (curl) o el selftest.
- **Probar en un movil de verdad**: nada de este bloque se probo en un aparato (sin movil ni GPU en esta tanda); ver
  "Probar a mano".

## Riesgos

- **Soltar con un aviso cuesta despues**: lo soltado (modelos, texturas en la RAM, sprites, audio) se vuelve a leer
  si hace falta: tirones si el sistema avisa a menudo con el juego delante (`RUNNING_LOW` repetido). El aviso moderado
  suelta poco a proposito; `memory.TrimOnPressure=0` lo apaga todo.
- **Esperas a la GPU con un aviso**: las texturas de los sprites esperan a la GPU (`waitIdle`, un frame). La cache de
  pipelines ya no espera a nada (revision): con subidas en segundo plano en marcha no se vacia y queda para el
  siguiente aviso critico (en un mundo abierto que sube texturas sin parar puede no vaciarse nunca: se pierden unos
  pocos MB, no se para el juego). En segundo plano esto corre en el hilo del juego dentro de `pumpEvents`; si
  Android manda a la vez un cambio de ciclo de vida (onStop/onDestroy), la glue espera a que el hilo del juego lo
  recoja.
- **La clase Java en memoria** (`InMemoryDexClassLoader`, Android 8+; el minimo del motor es 26 = Android 8): si un
  fabricante lo bloquea o falla `RegisterNatives`, se vuelve al sondeo cada 2 s (se dice en el registro). Sin probar en
  aparatos.
- **Capas del terreno en ETC2 en el aparato**: la primera vez gasta CPU en segundo plano (un cuarto de los nucleos) y
  disco en los datos de la app; mientras, RGBA8 como antes. Si el juego se cierra antes, se repite la proxima vez.
- **Anonimizado**: quita la carpeta del usuario y su nombre entre separadores de ruta; un nombre que salga fuera de
  una ruta (o en otra codificacion) se queda. El informe sigue llevando el final del registro: los juegos deben
  decirlo en su politica de privacidad (lo dicen el editor y el manual).
- **Clave del servidor dentro del juego**: cualquiera con el juego puede mandar informes falsos a ese proyecto (con
  los limites por IP y por proyecto). Remedio: clave nueva y version nueva del juego.
- **Imagenes sueltas**: la lista sale de buscar nombres de imagen en escenas, prefabs y scripts; una imagen cuyo
  nombre se construye en el script (`"icono_" + n + ".png"`) no se encuentra y va en RGBA8 (como antes).

## Probar a mano (GPU, editor, movil)

1. **Exportar a Android** un proyecto con interfaz, sprites, efectos y terreno, con *Texturas de movil* en "ASTC 4x4 +
   ETC2": el registro de la exportacion dice cuantas imagenes sueltas se convirtieron y cuales se quedan en RGBA8
   (`[Exportar] x.png sin ETC2 (PSNR ... dB < 40): RGBA8`). Mirar que la interfaz y el texto no salen borrosos.
2. **En el movil** (`adb logcat -s Cramion`): al arrancar, `[Memoria] Avisos de memoria del sistema al momento
   (onTrimMemory/onLowMemory)` y `[Texturas] Texturas de movil del paquete: ASTC si, ETC2 si`. Con terreno, el primer
   arranque comprime las capas (`[Terreno] Capas comprimidas para el proximo arranque ... color ETC2`) y el segundo las
   lee de la cache (`[Terreno] Capas (cache terreno_capas_etc2_...): color ETC2`). Mirar el terreno de cerca.
3. **Avisos con el juego delante**: `adb shell am send-trim-memory <paquete> RUNNING_LOW` y `COMPLETE`: el registro dice
   lo soltado (`[Memoria] Aviso del sistema (nivel 10)...`, `[Streaming] RAM (memoria): ...`); el juego sigue
   dibujando bien (sprites y efectos vuelven al momento, sin parpadeos raros).
4. **En segundo plano**: pulsar Inicio y `adb shell am send-trim-memory <paquete> BACKGROUND`, luego `COMPLETE`: los
   avisos salen en el registro AL MOMENTO (antes, al volver). Volver a la app: se ve bien, sin cuelgues.
   Con `memory.TrimCallbacks 0` (consola) y reiniciando: `se leen cada 2 s` y solo con el juego delante.
5. **Informe de cierre**: arrancar un web-api local en el PC (`python3 web-api/cramion_api.py serve --port 8000`,
   crear una cuenta y un proyecto con `POST /api/crash-projects`) y poner en *Configuraciones de compilacion > Informes
   de cierre* la direccion `http://127.0.0.1:8000/api/crash/<proyecto>?key=<clave>` y exportar para Windows. Forzar un
   cierre (un script que acceda a un puntero nulo) y reabrir: sale el dialogo (Enviar, Siempre, No, Nunca); con Enviar
   llega a `GET /api/crash/<proyecto>/reports` y el texto no lleva la carpeta del usuario (`C:/Users/<nombre>`). Con
   Nunca no vuelve a preguntar. Desde un script de opciones, `Game.setCrashReportConsent(1)` con el dialogo abierto lo
   cierra. En el movil hace falta una direccion https de pruebas: Android 9+ no deja http sin cifrar por defecto (el
   paquete no pide `usesCleartextTraffic`), tampoco a 127.0.0.1 con `adb reverse`.
6. **Editor (Windows)**: nada deberia cambiar: abrir proyectos con interfaz, sprites, terreno y efectos; exportar a
   Windows (BC7 como antes, sin texturas de movil).
7. **(Revision) Permiso con el raton capturado**: un juego que bloquea el raton al empezar (`Cursor.lockState`,
   primera persona) y un cierre anterior: el dialogo sale con el cursor visible y libre; al pulsar un boton el raton
   vuelve a quedar capturado. Lo mismo si lo cierra un script (`Game.setCrashReportConsent`).
8. **(Revision) Aviso durante la carga**: en el movil, con la pantalla de carga leyendo modelos, `adb shell am
   send-trim-memory <paquete> COMPLETE` (y lo mismo pulsando Inicio durante la carga): el aviso sale en el registro
   cuando termina la lectura de los modelos, sin cierres.

## Revision

Revisor independiente (6/12/2026) de todo `git diff main...rm2-android` (52 archivos): errores de logica,
retrocompatibilidad (escenas, prefabs, `.crdata`, mundos, juegos como Horizonz), sincronizacion (Vulkan, hilos, JNI),
fugas, coste cuando no se usa, casos limite, pruebas que no prueban nada y lo que el informe dice que hay.

### Lo pedido en el bloque, comprobado en el codigo

| Punto | Estado |
|---|---|
| 0. `.logs/` fuera del arbol | Hecho: `git ls-files .logs` vacio y `.logs/` en `.gitignore` (no puede volver a entrar). |
| 1. El presupuesto suelta de verdad | Hecho: `releaseUnusedModels` suelta `loaded_` de los modelos sin instancias (lo que ya esta en la escena se queda; `placed_` para `reset` y la recarga en caliente); la escena cuenta sus mallas y texturas en la misma cifra (`sceneModelBytes`, cliente "Escena" dentro del presupuesto); los avisos sueltan las texturas de la escena, el audio decodificado (solo voces paradas), los sprites y la cache de pipelines. |
| 2. Informes de cierre | Hecho: endpoint en `web-api/cramion_api.py` (limites de tamano, por proyecto, a disco, `selftest`); permiso del jugador (dialogo y API de scripts); apagado por defecto (sin direccion ni se pregunta ni se envia); las pruebas usan un servidor falso o local. |
| 3. ASTC/ETC2 fuera de los modelos | Hecho para interfaz, sprites, efectos y terreno. Decals no, y el motivo se sostiene: su atlas RGBA8 se llena con `blitImage` que escala cada imagen al tamano de capa y genera los mips tambien con blits, y un formato comprimido no puede ser destino de un blit; haria falta otro atlas por formato con capas ya del tamano justo (diseno aparte, sin GPU para probarlo aqui). |
| 4. `onTrimMemory` al momento sin GameActivity | Hecho: clase Java en memoria + `RegisterNatives`; el aviso despierta al hilo del juego (`ALooper_wake`) y se atiende tambien en segundo plano (`setBackgroundHandler`); sondeo cada 2 s de respaldo. |
| 5. Android arm64-v8a y armeabi-v7a | Compilan, tambien despues de los cambios de la revision (abajo). |

### Arreglado en la revision

1. **El presupuesto soltaba de mas** (`MemoryPressure.cpp`): en `tickAssetRam`, despues de pedir a los clientes que
   soltaran (pasada del presupuesto), `enforceRamBudget` recibia la cifra de la escena de *antes* de soltar. Si la
   escena bajaba (texturas soltadas), el AssetManager soltaba igualmente modelos libres que ya cabian, que despues se
   volvian a leer del disco. Ahora, si los clientes soltaron algo, se vuelve a medir (`measureClients`). Prueba nueva
   que falla sin el arreglo (comprobado quitandolo).
2. **La cache de pipelines podia parar el juego hasta 10 s** (`VulkanDevice::trimPipelineCache`): con un aviso critico
   llamaba a `drainTasks()` (espera a las subidas en segundo plano, hasta 10 s, tambien en segundo plano dentro de
   `pumpEvents`) y, si no acababan, la cambiaba igual. Ninguna tarea en segundo plano crea pipelines (todos se crean en
   el hilo principal pidiendo `device.pipelineCache()` en ese momento; nadie guarda el handle), asi que la espera no
   protegia nada. Ahora, con tareas en marcha, no se toca y queda para el siguiente aviso critico; nunca espera.
3. **Carrera con el hilo de carga de la escena** (`PlayerMain.cpp`): mientras el hilo de la pantalla de carga lee los
   modelos (`SceneLoad::Stage::Models`, `asset_manager.loadModel` en un `std::async`), el bucle seguia llamando a
   `memory::tickAssetRam` en cada frame: medir recorre la tabla de modelos del AssetManager y soltar (presupuesto o
   aviso) la cambia mientras el hilo la llena (comportamiento indefinido; posible cierre). Ya pasaba en main con la
   medida de cada segundo, pero este bloque lo hacia mas probable: los avisos se atienden al momento, tambien en
   segundo plano (justo cuando el jugador sale de una carga larga). Ahora, mientras ese hilo esta leyendo (etapa
   `Models` y `models_done` por debajo del total; el contador es atomico y sube despues de cada `loadModel`), no se
   llama ni desde el bucle ni desde el manejador de segundo plano; el aviso queda pendiente (`notifyTrimMemory`
   guarda el mayor) y se atiende en cuanto el hilo lee el ultimo modelo. En Android el hilo despierta entonces al
   del juego (`wakeForBackgroundWork`), asi que en segundo plano tambien se atiende ya, sin esperar a volver.
4. **El dialogo del permiso no se podia pulsar con el raton capturado** (`PlayerMain.cpp`): un juego en primera persona
   que bloquea el raton al empezar dejaba el dialogo sin cursor. Ahora el raton queda libre mientras se pregunta y, al
   cerrarse (boton o script), vuelve a lo que piden los scripts (`scripts.cursorLocked()`).
5. **`sceneModelBytes`**: reserva la tabla de buffers vistos (se mide una vez por segundo; con miles de modelos la tabla
   se rehacia varias veces en cada medida).
6. **Prueba que no probaba**: `releaseUnusedModels` solo se probaba con un `RenderSync` vacio (devuelve 0 sin mirar
   nada). Prueba nueva con `RenderSync::sync` de verdad (renderizador sin inicializar, sin GPU): un cubo dibujado pasa
   a la escena y RenderSync guarda su asset; sin instancias deja de guardarlo (una vez), el AssetManager lo suelta con
   un aviso critico, y al volver a dibujarse sale de la escena sin leer el modelo otra vez.

Manual al dia: `memoria.html` (la cache de pipelines no espera; los avisos durante la lectura de modelos esperan) e
`informes-de-cierre.html` (el raton se suelta con el dialogo). Arriba, el riesgo de las esperas y la entrada del
CHANGELOG corregidos, y dos pasos mas en "Probar a mano" (7 y 8).

### Revisado y bien (sin cambios)

- JNI y dex: el dex incrustado es valido (formato 038, Android 8+ como `InMemoryDexClassLoader`; adler32, SHA-1 y
  tamano correctos) y declara `org.cramion.MemoryCallbacks` (`ComponentCallbacks2`, `onTrimMemory`/`onLowMemory` y
  los dos metodos nativos); `RegisterNatives` va antes de crear el objeto y registrarlo; las referencias locales van
  en un marco (`PushLocalFrame`) que se suelta en todos los caminos y las globales solo se crean si todo salio bien;
  un fallo deja el sondeo cada 2 s (se intenta una sola vez, no en cada frame); `ALooper_wake` solo despierta (el
  aviso se atiende en el hilo del juego), y `_exit(0)` al final de `android_main` evita el aborto de un hilo
  enganchado a Java sin `DetachCurrentThread`.
- `loaded_`/`placed_`: lo soltado se vuelve a pedir solo para una pieza nueva; `modelAsset` no lee del disco; `reset` y
  la recarga en caliente siguen viendo los modelos soltados.
- Audio: solo se sueltan las voces paradas que no se reproducen; el resource manager de miniaudio comparte los datos.
- Sprites: `trimTextures` espera a la GPU antes de destruir; texturas de movil con formato UNORM en todos los sitios
  (el mismo que el PNG en RGBA8) y control de nitidez (PSNR) en la exportacion y en el terreno.
- Permiso: por defecto (sin direccion) no cambia nada; "nunca" vacia la cola; un script con el dialogo abierto lo
  cierra; el anonimizado se aplica antes de enviar.
- web-api: clave con hash y `compare_digest`, la misma respuesta con clave mala o proyecto inexistente, limites de
  cuerpo e informe, por hora e IP, tope de informes y de bytes por proyecto, la IP no se guarda.
- Retrocompatibilidad: no cambia ningun formato de escena, prefab, `.crdata` ni mundo; el `.crtx` de las texturas de
  movil sigue en la version 1 y solo gana entradas (las imagenes sueltas, con su propia clave): un paquete de antes
  se lee igual. Lo nuevo solo actua en Android, con un aviso del sistema, con presupuesto (apagado por defecto) o
  con texturas de movil en el paquete.
  En el PC, con los valores por defecto, el coste es medir la escena una vez por segundo (antes solo el AssetManager).

### Pruebas despues de la revision

Todas con `bajo.sh`, una detras de otra, sin GPU ni ventanas, despues de compilar con los cambios de la revision.

| Prueba | Resultado |
|---|---|
| `CramionRamCrashTests` | TODO OK (87; 8 nuevas: lo soltado por un cliente ya no cuenta, y `RenderSync::sync` de verdad con `releaseUnusedModels`). Con el arreglo 1 quitado a proposito, la prueba nueva da FALLO (comprobado y vuelto a poner). |
| `CramionMobileTextureTests` | TODO OK (65) |
| `CramionApiCoreApiTests` | 164 comprobaciones, 0 fallos |
| `CramionTextureTests` | TODO OK (17) |
| `CramionScriptingTests` | 40 comprobaciones, 0 fallos |
| `web-api`: `python cramion_api.py selftest` | OK (29) |
| `web-api`: `python test_api.py` | OK |

Compilacion (`compila.sh build-rm`): `CramionPlayer` y las pruebas, sin avisos nuevos (los de `getenv`, el `switch` de
`createUiTextureCompressed` y `readBytes` sin usar ya estaban en main). `CramionEditor` no se pidio aparte (la revision
no toca su codigo: solo `PlayerMain.cpp`, del reproductor), pero se recompilo y enlazo igual como dependencia del
objetivo de Android (abajo).

Android, uno detras de otro y despues de los cambios de la revision (commit 37dbdbe):
- `cramion_android_arm64-v8a`: OK (`libmain.so` enlazada; recompila `PlayerMain.cpp`, `MemoryPressure.cpp`,
  `RenderSync.cpp` y `VulkanDevice.cpp`; antes, como dependencia, recompila y enlaza `CramionEditor.exe`). Sin avisos
  nuevos.
- `cramion_android_armeabi-v7a`: OK (`libmain.so` enlazada). Sin avisos nuevos (`compatForced` y `readBytes` sin
  usar ya salian en main).

### Riesgos (ademas de los de arriba)

- `AudioSystem::decodedBytes` cuenta de mas si varias voces comparten el mismo sonido decodificado (solo la cifra: lo
  que se suelta no cambia).
- En Android con texturas de movil, la carpeta de la cache de usuario (`setUserTextureCacheFolder`) queda puesta: en
  una GPU Android con BC (rara) la vegetacion y el terreno guardan tambien su cache BC7 en los datos de la app.
- Con la carrera arreglada, un aviso que llega mientras se leen los modelos de una escena espera a que acabe esa
  lectura (segundos en una escena grande); justo entonces la RAM esta subiendo, y el sistema podria cerrar el juego
  antes (como pasaba en main con el sondeo cada 2 s).
- La cache de pipelines puede no vaciarse nunca en un juego que sube texturas sin parar (ver Riesgos).
- Nada de lo cambiado en la revision se probo en un aparato ni con GPU; la prueba de `RenderSync::sync` sin GPU solo
  cubre un mundo con un cubo (lo que llama al renderizador sin inicializar son setters sin Vulkan).
