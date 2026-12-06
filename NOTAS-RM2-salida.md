# NOTAS rm2-salida — Salida de imagen, segunda tanda (HDR exacto, Reflex completo, LUT)

Rama `rm2-salida` (desde `main` dd0e5ca, 2.8.0 sin publicar). Termina lo pendiente de `NOTAS-RM-salida.md`.
Todo sigue apagado por defecto: sin salida HDR ni baja latencia, ningun pase nuevo se graba y la imagen, la
presentacion, el ritmo de los frames y las escenas son los de antes. Lo unico que cambia con todo apagado es la LUT
`.cube` (sin `waitIdle` al cambiar, recarga al editarla en disco) y el campo `color_lut` del Inspector (con buscador).
El indicador de latencia de Reflex (`latency_flash`) esta apagado por defecto aunque se active la baja latencia.

## Entrada para el CHANGELOG (estilo del proyecto)

- **Salida HDR exacta por canal y con el tono de la escena**: el mapa de ganancia ya no es una aproximacion por
  luminancia con AgX. Una variante de la composicion (`composite.frag` con `CRAMION_HDR_GAIN`,
  `composite_hdr_gain.frag.spv`) usa los mismos ajustes y el mismo tonemapper que eligio la escena (PBR Neutral, ACES,
  AgX, AgX Punchy o ninguno), con la exposicion, el bloom, los rayos, los destellos y la gradacion en HDR de ese
  frame, y escribe por canal lo que la pantalla HDR da de mas: el tono con el hombro llevado hasta los nits maximos
  (`pico * T(x / pico)`) entre el SDR, solo donde el SDR ya llega a su blanco (el peso, por el canal mas alto). La
  saturacion y la viveza de la escena se aplican con los mismos pesos al SDR y al HDR (un look en blanco y negro
  sigue en blanco y negro en las luces) y con el filtro de daltonismo la ganancia es comun (la de la luminancia). La
  salida multiplica por la ganancia (0..pico por canal) la imagen ya gradada: sin LUT ni vineta el resultado es el
  tono HDR exacto, y con ellas se conserva la gradacion. Mapa RGBA16F a la resolucion de la imagen final (tambien con
  la cadena corta de FSR 1).
- **La UI en el mundo, los planos de video, los contornos y los gizmos no se aclaran en HDR**: tras la composicion
  se copia la imagen de la escena; donde la imagen final ya no es esa (se dibujo algo encima), sin ganancia.
- **NVIDIA Reflex completo**: la cola de transferencia (subidas del streaming) se marca fuera de banda
  (`vkQueueNotifyOutOfBandNV`); marcas de simulacion y de envio completas tambien sin `beginLatencyFrame` (editor);
  **indicador de latencia** (marca TRIGGER_FLASH con el clic izquierdo en el juego) con el ajuste nuevo
  `latency_flash` (apagado por defecto; casilla en Ajustes de render > Salida); el tope de FPS del juego
  (`fps_limit`) lo aplica Reflex (`minimumIntervalUs`) o Anti-Lag 2 (`maxFPS`) antes de leer la entrada, y el bucle
  del juego ya no espera otra vez al final del frame; boost como antes. **Latencia del PC** con Reflex: de la entrada
  (o el inicio de la simulacion) a lo ultimo del frame (fin del render en la GPU o de la presentacion), y por partes
  (simulacion, envio, presentacion, driver, cola del sistema, GPU), al final de la linea `[Rendimiento]`
  (`| latencia del PC X ms (...)`, solo con Reflex) y en `Graphics.get("pc_latency_ms")`.
- **LUT .cube**: cache de 4 LUT subidas (cambiar de volumen no relee el disco ni espera a la GPU: el binding de cada
  hueco de frame se cambia cuando ese hueco ya no esta en vuelo); editar el `.cube` en disco lo recarga (se mira la
  fecha cada segundo; si el archivo nuevo no se puede leer se queda la LUT anterior, y una que fallo se reintenta
  cuando el archivo cambia). Inspector: el campo `LUT (.cube)` del PostProcessing tiene el buscador de archivos
  (los `.cube` de Assets; el panel Proyecto no los enseña, asi que no se arrastran desde ahi).
- **Manual**: pagina nueva "Salida de imagen: HDR, baja latencia y LUT" (Graficos) y las opciones de salida en la
  tabla de `Graphics` y la LUT en la del PostProcessing.

## Archivos

- `CramionFX/shaders/composite.frag`: `applyTone()` (el mismo `if` de antes en una funcion) y, solo con
  `CRAMION_HDR_GAIN`, push constant y la salida del mapa de ganancia tras el tono (con la saturacion, la viveza y el
  daltonismo). Sin el define el shader hace exactamente lo mismo que antes (SPIR-V comprobado: solo cambia la forma
  del control de flujo, la aritmetica es la misma).
- `CramionFX/CMakeLists.txt`: compila `composite.frag` otra vez con `-DCRAMION_HDR_GAIN=1` ->
  `composite_hdr_gain.frag.spv` (solo Vulkan 1.3; el modo compatible no tiene HDR).
- `CramionFX/shaders/hdr_output.frag`: bindings nuevos (escena tras FXAA, UI, mapa de ganancia, `ldr_color_` y la
  copia tras la composicion); ganancia por canal 0..pico; sin el buffer de exposicion ni la curva AgX propia.
- `CramionFX/include/CramionFX/vk/GpuTypes.h`: `GpuHdrOutputPush` con otros campos (sigue en 32 bytes) y
  `GpuHdrGainPush` (16 bytes).
- `CramionFX/src/vk/VulkanRendererOutput.cpp`: mapa de ganancia (`recordHdrGain`), copia de la escena
  (`recordHdrSceneSnapshot`), `ensureHdrSceneTargets`, sets de salida solo con todo escrito
  (`hdr_output_written_`), sin mapa ni copia con las vistas del editor; Reflex (fuera de banda, tope de FPS, marcas,
  indicador de latencia con `latency_flash`, latencia del PC); Anti-Lag 2 con tope; `frameRateCapByDriver()`;
  cache de LUT (`uploadColorLut`, `loadColorLut`, `bindColorLutSlot`, `releaseColorLuts`, recarga que no pierde la
  anterior si falla).
- `CramionFX/include/CramionFX/vk/VulkanRenderer.h`: miembros de lo anterior, `latencyTriggerFlash()`,
  `frameRateCapByDriver()`, `OutputStatus::breakdown`.
- `CramionFX/src/vk/VulkanRenderer.cpp` (compartido): 3 lineas — la llamada a `recordHdrGain` tras la composicion,
  la de `recordHdrSceneSnapshot` tras la cadena de composicion y `fillColorLutSettings(settings, frame_index)`.
- `CramionFX/include/CramionFX/vk/GraphicsSettings.h`: `latency_flash` (al final del struct, `false`).
- `CramionFX/include/CramionFX/vk/DisplayOutput.h`, `src/vk/DisplayOutput.cpp`: logica sin GPU (pico, hombro,
  `hdrGain` por canal con saturacion / viveza / daltonismo, mascara de UI, victima de la cache de LUT, intervalo de
  Reflex, maxFPS de Anti-Lag, `latencyBackendCapsFps`, `ReflexFrameTimes` -> `LatencyBreakdown`, media movil).
- `CramionFX/include/CramionFX/vk/VulkanDevice.h`, `src/vk/VulkanDevice.cpp`: `notifyTransferQueueOutOfBand()`.
- `CramionEditor/player/PlayerMain.cpp`: `latencyTriggerFlash()` con el clic izquierdo (no hace nada sin
  `latency_flash`); la latencia del PC al final de `[Rendimiento]` solo con Reflex (sin Reflex la linea es la de
  antes); el `FrameLimiter` no espera cuando el tope ya lo aplica el driver.
- `CramionEditor/src/GraphicsConfig.cpp`: lectura `pc_latency_ms`; opcion `latency_flash` (Graphics.set/get y
  `Graphics.ini`, clave nueva al final de las de salida; los ini de antes no la traen: apagada); descripcion de
  `fps_limit`.
- `CramionEditor/src/EditorApp.cpp`: casilla "Indicador de latencia (Reflex)" en Ajustes de render > Salida (solo
  con la baja latencia activada).
- `CramionEditor/src/PropertyInspector.cpp`: `color_lut` es una ruta de archivo `.cube` (con el buscador; soltar
  solo valdria con un `.cube` arrastrado del Proyecto, que no los lista).
- `CramionCore/tests/OutputTests.cpp`: pruebas nuevas.
- `CramionCore/src/ecs/Components.cpp` (de la revision): solo el texto de ayuda del campo `color_lut`.
- `docs-src/pages/salida-imagen.html` (nueva, registrada al final de "Graficos" en `docs-src/pages.json`),
  `docs-src/pages/graphics.html` (opciones de salida), `docs-src/pages/componentes-basicos.html` (LUT del
  PostProcessing). No se regenero `docs/manual`.

## CVars y API

- Sin CVars nuevas (siguen `render.output.LowLatency` y `render.output.Hdr`).
- Graphics: `latency_flash` (true/false, por defecto false; se guarda en `Graphics.ini`), `pc_latency_ms` (lectura;
  0 sin Reflex). Sin cambios en el SDK (las opciones de Graphics van por nombre): no hizo falta `cramion_sdkgen`.
- C++: `VulkanRenderer::latencyTriggerFlash()`, `VulkanRenderer::frameRateCapByDriver()`,
  `OutputStatus::breakdown` (`gfx::LatencyBreakdown`), `VulkanDevice::notifyTransferQueueOutOfBand()`,
  `gfx::hdrGain`, `gfx::latencyBackendCapsFps`, `GraphicsSettings::latency_flash`; de la revision,
  `gfx::accumulateReflexReport`.

## Pruebas

Compilado con `compila.sh` en `build-rm` (Windows, Clang): `CramionOutputTests` y `CramionFX_shaders` (sale
`composite_hdr_gain.frag.spv`), y despues `CramionPlayer`, `CramionEditor`, `CramionCoreTests` y
`CramionApiGraphicsApiTests`, sin errores ni avisos nuevos. Los shaders tocados, tambien con glslc a mano:
`composite.frag` (Vulkan 1.3 con y sin `CRAMION_HDR_GAIN`, y compatible 1.0) y `hdr_output.frag` (1.3 y
compatible). Sin el define, el SPIR-V de la composicion solo cambia en la forma del control de flujo.

Resultados (`ctest -R` con `bajo.sh`, una a una; las tres con la etiqueta `rapidos`):

- `CramionOutputTests`: **99 comprobaciones, 0 fallos** (67 en la primera tanda). Nuevas de esta tanda: pico y
  hombro; ganancia 1 en medios tonos y en el negro (tambien con saturacion y viveza); recorte exacto (3 -> 3,
  12 -> 5, 0,5 -> 0,5); monotono y acotado (SDR <= HDR <= pico) con recorte, Reinhard y PBR Neutral; las luces
  llegan cerca del pico; por canal (20; 0,05; 0,02) -> (5; 1; 1); saturacion 0 -> ganancia igual en los tres
  canales; daltonismo -> ganancia comun (a media fuerza, a medio camino); ganancia uniforme igual con saturacion y
  viveza; saturacion 1,3 -> el canal recortado en SDR gana mas; NaN / infinito / negativos -> 0..pico; mascara de
  UI (1/255 de margen); tamanos de las push constants; cache de LUT (6); intervalo de Reflex y maxFPS de Anti-Lag;
  tope de FPS del driver solo con Reflex / Anti-Lag 2 y un tope valido; `latency_flash` apagado por defecto;
  latencia del PC por partes, muestras incompletas o absurdas, media movil.
- `CramionCoreTests`: 102 comprobaciones, 0 fallos.
- `CramionApiGraphicsApiTests`: 69 comprobaciones, 0 fallos.

Sin pruebas con GPU ni ventana (no se abrio el editor, el Player ni ninguna ventana): ver "Probar a mano".
Tras la revision las cifras son otras (`CramionOutputTests` 110): ver "Pruebas de la revision".

## Revision del trabajo a medias (lo que se cambio al terminarlo)

- **Saturacion y viveza fuera del mapa**: la ganancia salia del tono antes de la saturacion y se multiplicaba por la
  imagen ya saturada: con un look en blanco y negro (saturacion 0) las luces salian de color en HDR, y con la
  saturacion alta el color de las luces no era el del tono HDR saturado. Ahora el mapa aplica la saturacion y la viveza con los
  mismos pesos en el SDR y en el HDR, y la ganancia va de 0 al pico (antes de 1 al pico: con saturacion un canal
  puede bajar).
- **Daltonismo**: una ganancia por canal devolvia en las luces los colores que el filtro quita. Ahora, con el filtro,
  la ganancia es comun (la de la luminancia) segun su fuerza.
- **TRIGGER_FLASH en cada clic**: con Reflex, el driver dibuja un destello en cada clic marcado: era un cambio
  visible en cualquier juego con la baja latencia activada. Ahora solo con `latency_flash` (apagado por defecto).
- **Doble tope de FPS**: con Reflex / Anti-Lag 2 y `fps_limit`, el driver esperaba y el `FrameLimiter` del bucle
  tambien. Ahora el bucle no espera si el driver ya aplica el tope (`frameRateCapByDriver()`: con Reflex solo cuando
  el intervalo ya se dio al driver; sin swapchain, por ejemplo minimizado, nunca).
- **`[PC ...]` en medio de `[Rendimiento]`**: iba entre la latencia y la salida (los campos de antes se movian).
  Ahora va al final de la linea, tras la RAM.
- **Mapa y copia en el editor**: se grababan aunque la escena de la swapchain no se vea (las vistas del editor son
  imagenes de ImGui). Ahora no (`view_images_used_`).
- **Sets de la salida HDR sin escribir**: si `writeOutputDescriptors` salia antes de tiempo, la salida HDR podia
  grabarse con descriptores sin escribir. Ahora solo con `hdr_output_written_`.
- **Recarga de una LUT rota**: se marcaba la de ahora como vieja antes de leer la nueva; si la nueva fallaba (archivo
  a medio guardar) la LUT desaparecia. Ahora se queda la anterior hasta que el archivo vuelva a cambiar.
- Las pruebas no compilaban (`hdrChannelGain` con otra firma): reescritas con `hdrGain`.

## Decisiones

- **Por que no un `ldr_color_` de 16 bits**: lo pedian las notas como forma de hacerlo exacto, pero `ldr_color_` lo
  escriben y leen con su formato 8 pipelines creados una vez (composicion, contornos, gizmos, UI en el mundo, video,
  EASU/RCAS de 8 bits), las capturas (`readback` en RGBA8), las vistas del editor (`copyImage` a imagenes RGBA8),
  las Render Textures y la VR. Cambiarlo al encender el HDR obligaba a rehacer todos esos pipelines y conversiones,
  en un archivo compartido y sin poder probar en GPU. El mapa de ganancia en float aparte da lo mismo que se buscaba:
  la ganancia sale de la imagen HDR real (16 bits, antes del tono) con el tonemapper real, por canal, y solo se
  multiplica por la imagen de 8 bits ya gradada (cuantizacion relativa ~1/255 en las luces, invisible). Las
  capturas, el editor y la VR siguen viendo la imagen SDR de siempre.
- **Mascara de la UI en el mundo por comparacion**: en vez de cambiar las mezclas de `WorldUiPass` y del video (que
  afectarian al SDR), se compara la imagen final con una copia tomada tras la composicion. El ruido de dither de la
  composicion es el mismo en las dos (depende del pixel), asi que no da falsos positivos; un borde semitransparente
  cuenta como tapado (sin ganancia), y un pixel de UI identico al de la escena (rarisimo) se aclararia.
- **La LUT y la vineta van fuera del mapa** (se multiplican): una LUT no es invertible en general y en HDR no tiene
  datos por encima de 1. Con la ganancia multiplicando la imagen gradada se conserva el color de la LUT y las luces
  suben con el tono HDR.

## Pendiente (y por que)

- **Vista Escena / Juego del editor en HDR**: siguen al brillo de papel (sin luces por encima). Son imagenes RGBA8
  dibujadas por ImGui dentro de la capa de UI, que en HDR va siempre al papel. Hacerlo bien pide: guardar por vista
  (2 huecos) una copia del mapa de ganancia y de la copia de la escena (tambien en los frames que no presentan),
  que el editor diga en que rectangulo de la ventana dibuja cada vista, y en `hdr_output.frag` aplicar la ganancia
  solo donde el pixel de la UI es el de la imagen de la vista (comparando, para no aclarar menus o ventanas encima).
  Son cambios en `EditorApp`, `ImGuiLayer` y el renderizador que no se pueden comprobar sin abrir el editor en una
  pantalla HDR; queda documentado el diseno. El juego exportado (y el Player) si tiene el HDR completo.
- **Marcas fuera de banda por envio** (`OUT_OF_BAND_RENDERSUBMIT_*`, `OUT_OF_BAND_PRESENT_*`): se avisa de la cola
  de transferencia con `vkQueueNotifyOutOfBandNV`, que es lo que pide NVIDIA para colas que no son del frame; las
  marcas por envio necesitarian la swapchain dentro de `VulkanDevice::submitUpload` (otro hilo). No hay otra cola
  de presentacion fuera de banda en el motor.
- **Marcas de Reflex desde otros hilos**: el bucle del juego es de un hilo (simulacion y render en el mismo); no hay
  hilo de simulacion aparte al que poner marcas.
- **PC Latency Ping**: solo existe en la API de D3D (Reflex SDK); en Vulkan no hay marca de ping. La medida de
  latencia del PC va por `vkGetLatencyTimingsNV`.
- **Indicador de latencia en el editor**: solo el Player marca el clic (en el editor el clic es de la interfaz).
- **Android / modo compatible**: HDR y baja latencia siguen forzados apagados (sin dispositivos para probar; el
  shader del mapa de ganancia solo se compila para Vulkan 1.3).
- **Capturas, Render Textures y VR en HDR**: siguen en SDR (por diseno: usan `ldr_color_` de 8 bits).
- Probar en GPU (no se abrio ninguna ventana).

## Riesgos

- `composite.frag` cambia de forma (el tono en una funcion, mismo calculo): si otro bloque toca esa zona habra
  conflicto al fusionar; el comportamiento sin el define es identico. Si otro bloque anade un paso entre el tono y
  la LUT (o cambia la saturacion / viveza), hay que repetirlo en el bloque `CRAMION_HDR_GAIN` y en `hdrGain`
  (DisplayOutput.cpp).
- El pipeline del mapa de ganancia usa los sets de la composicion (layout identico, distinto objeto): valido en
  Vulkan; si otro bloque anade un binding a la composicion hay que anadirlo tambien en `composite_bindings` de
  `createOutputTargets` (VulkanRendererOutput.cpp).
- En HDR, una copia RGBA8 de la imagen y un mapa RGBA16F a la resolucion de salida (4K: 33 + 66 MB) y un pase de
  composicion mas (la mitad del shader). La memoria, siempre que haya salida HDR (tambien en el editor, que no la
  usa: ver "Revision"); el pase, solo sin vistas del editor, y la copia, ademas, solo en los frames con algo dibujado
  tras la composicion.
- Bordes: en el borde de una UI en el mundo semitransparente sobre una luz fuerte puede quedar 1 px con ganancia; el
  FXAA mezcla pixeles de los dos lados de un borde y el mapa no (un borde muy brillante puede salir un poco mas
  blando o mas duro que en SDR). Con saturaciones extremas (cerca de 2) un canal que el SDR deja en 0 no sube.
- La recarga de una LUT nueva sube la textura con `submitOneTime` (espera a su propio envio, no a toda la GPU): un
  tiron pequeno al cargar una LUT que no estaba en la cache.
- `GpuHdrOutputPush` cambia de campos (mismo tamano); solo lo usa `hdr_output.frag`.
- Con Reflex / Anti-Lag 2 y `fps_limit`, el ritmo lo marca el driver: si un driver ignora el tope, el juego iria sin
  tope (el log de `[Rendimiento]` lo enseña en los FPS). En el primer frame con un tope nuevo de Reflex espera el
  bucle (como antes).

## Probar a mano (GPU / editor)

1. Todo apagado: misma imagen, mismo `[Rendimiento]` y mismo log que en 2.8.0.
2. `render.output.Hdr 1` con Windows en HDR, en el juego exportado: el sol y las luces fuertes brillan por encima del
   blanco de la UI con el color del tonemapper de la escena (probar Neutral, ACES, AgX); los medios tonos iguales que
   en SDR; con una LUT `.cube` la gradacion se conserva en las luces; con saturacion 0 (blanco y negro) las luces
   siguen grises; con el filtro de daltonismo no vuelven los colores; un cartel de UI en el mundo, un plano de video
   y los contornos de juego delante del sol NO deslumbran; `hdr_max_nits` cambia hasta donde suben las luces.
3. Con FSR 1 (cadena corta) y con DLSS/FSR 3: lo mismo (el mapa se calcula a la resolucion de salida).
4. NVIDIA con `low_latency on/boost`: el log dice "Reflex: cola de transferencia fuera de banda"; `[Rendimiento]`
   acaba en `| latencia del PC X ms (...)`; con un tope de FPS (`fps_limit`) los FPS se quedan en el tope (y no por
   debajo: el bucle ya no espera otra vez); con `latency_flash` activado, el indicador de latencia de Reflex
   (superposicion de NVIDIA / monitor con Reflex Analyzer) parpadea con el clic, y sin el no.
5. AMD con Anti-Lag 2 y tope de FPS: se queda en el tope. Minimizar el juego con tope: no sube la CPU.
6. Editor: en el PostProcessing, el boton de buscar del campo LUT lista los `.cube`; editar el `.cube` y guardarlo
   lo recarga en un segundo; guardar un `.cube` roto deja la LUT de antes (y un error en el log); dos volumenes con
   LUT distintas: cruzar el borde no da tirones (sin "LUT de color:" en el log al volver a una ya cargada).
7. Editor con salida HDR: las vistas se ven al brillo de papel (lo esperado) y sin pases extra en la GPU (la
   memoria del mapa y de la copia si se reserva: ver "Revision").
8. (Revision) Con Reflex, la `latencia del PC` de `[Rendimiento]` se parece a la *PC Latency* de la superposicion
   de NVIDIA (antes salia algo mas baja: contaba frames aun en la GPU). Si Reflex falla en marcha (log "se sigue sin
   el"), la linea deja de llevar `latencia del PC` y `pc_latency_ms` vuelve a 0.
9. (Revision) HDR en un juego sin UI en el mundo, video, contornos ni lineas de depuracion: la misma imagen que con
   la copia (en RenderDoc / Nsight ya no sale la copia a `HdrSceneSnapshot`); al aparecer un cartel de UI en el mundo
   delante del sol, el cartel sigue sin deslumbrar desde su primer frame.
10. (Revision 06/12) HDR con `hdr_max_nits` igual a `hdr_paper_white` (sin margen): la misma imagen que antes y sin
    el pase del mapa (`HdrGain`) ni la copia en RenderDoc / Nsight; al subir `hdr_max_nits` vuelven los dos.

## Revision

Revision independiente de `git diff main...rm2-salida` (22 archivos, los 4 commits del bloque) antes de fusionar.
Se miro la logica, la retrocompatibilidad (escenas, prefabs, `.crdata`, `Graphics.ini`, juegos como Horizonz), la
sincronizacion de Vulkan y de hilos, fugas, el coste con todo apagado, los casos limite, las pruebas y lo que las
notas y el manual dicen que hay. Empezo el 04/12 y se corto por el limite de uso con sus arreglos sin commit y sin
compilar (copia en `v3-tanda/respaldo-0612`). Se termino el 06/12: cada arreglo a medias se reviso uno a uno (todos
bien encaminados: se quedan como estaban), se compilo, se pasaron las pruebas y se hizo otra pasada completa del
bloque, porque la lista de hallazgos del 04/12 se perdio. Lo marcado "(06/12)" es de esa segunda pasada.

### Arreglado

- **La latencia del PC de Reflex salia baja** (`DisplayOutput.cpp`, `VulkanRendererOutput.cpp`): cada 16 frames
  se leian los tiempos de Reflex justo despues de presentar, y los ultimos frames de la lista (uno o dos) seguian
  en la GPU (`gpuRenderEndTimeUs` 0). `reflexBreakdown` les ponia de final el de la presentacion (solo la CPU:
  p. ej. 3,6 ms en vez de 12) y, como quedaban ya medidos, no se volvian a medir: la media movil y `latency_ms`
  quedaban por debajo de la real. (La primera tanda descartaba esos frames; el cambio del trabajo a medias, que
  mide "hasta lo ultimo" del frame, los volvio a contar.) Ahora un frame sin el final en la GPU no es una muestra,
  y `accumulateReflexReport` (nueva) ordena la lista por `presentID` y deja los que siguen en vuelo para la
  consulta siguiente.
- **La latencia del PC se quedaba tras fallar Reflex**: si `setLatencySleepModeNV` o `latencySleepNV` fallaban en
  marcha se seguia sin Reflex, pero `OutputStatus::breakdown` seguia dando la ultima media (`[Rendimiento]` y
  `pc_latency_ms` con un valor viejo para siempre). Ahora solo con Reflex en uso.
- **Copia de la escena en cada frame HDR** (`recordHdrSceneSnapshot`): se copiaba `ldr_color_` (a 4K, unos 33 MB
  leidos y 33 escritos por frame) aunque no se fuera a dibujar nada encima, que es lo normal en un juego sin UI en
  el mundo. Ahora solo si hay algo que pueda dibujarse entre la composicion y el FXAA (video, UI en el mundo,
  contornos de juego o de seleccion, gizmos, lineas de depuracion; las mismas listas que miran esos pases, sin
  sus otras condiciones: si alguna duda, se copia); si no, `ui_mask` 0 y la misma imagen (sin nada encima la
  imagen final es la compuesta y la mascara daria 0 en todas partes). Un comentario en `recordCommandBuffer` y en
  la funcion avisa de que un pase nuevo ahi tiene que contar.
- **Coste de la cache de LUT sin LUT**: `releaseColorLuts` montaba un vector por frame aunque no hubiera nada que
  soltar; ahora sale antes (mismo resultado que `lutCacheVictim` en ese caso).
- **El manual y las notas decian que el `.cube` se puede soltar en el campo**: el panel Proyecto no enseña los
  `.cube` (no hay nada que arrastrar). Corregido en `salida-imagen.html` y aqui; el coste del HDR en el manual
  tambien (la copia ya no es por frame).
- **Pruebas**: el caso "sin GPU, hasta la presentacion" probaba justo el error de arriba; ahora prueba lo
  contrario, y hay pruebas de la consulta de Reflex (orden, ya medidos, en vuelo que se mide en la siguiente) y una
  nueva, `testShaderSync`: lee `composite.frag` y `hdr_output.frag` (sin comentarios ni espacios) y falla si entre
  el tono y la LUT hay algo mas que la saturacion, la viveza y el tope (lo que repite el mapa: el riesgo de las
  notas pasa a ser una prueba que falla) o si las formulas del mapa y de la mascara ya no son las de `hdrGain` y
  `hdrUiCover` (las pruebas de C++ dejarian de probar lo que va en la GPU).
- **(06/12) Reflex seguia durmiendo tras fallar** (`latencySleep`): con un tope de FPS nuevo se vuelve a aplicar
  el modo (`applyLatencyMode`); si `setLatencySleepModeNV` fallaba ahi, el renderizador pasaba a "sin Reflex" pero
  ese frame aun llamaba a `latencySleepNV` con el modo de antes. Ahora sale del caso de Reflex en cuanto falla.
- **(06/12) Mapa de ganancia sin margen** (`hdrGainWanted`): con `hdr_max_nits` <= `hdr_paper_white` (pico 1)
  `hdr_output.frag` no aplica la ganancia (`peak > 1.001`), pero el pase del mapa (y la copia) se grababan igual
  en cada frame. Ahora no se graban (la salida ya recibe `gain_strength` 0).
- **(06/12) Ayuda del campo LUT** (`Components.cpp`, solo el texto): decia "relativo al proyecto", pero la ruta se
  resuelve desde la raiz de Assets (`RenderSync`), que es lo que da el buscador del Inspector y lo que dice el
  manual: ahora "relativo a Assets". No se guarda en nada (`pathFieldOf` reconoce el campo por la clave) y es el
  texto que pondria `cramion_docgen` en la tabla del PostProcessing.
- **(06/12) `testShaderSync`**: sin las fuentes de los shaders se saltaba en silencio (si `__FILE__` dejara de dar
  la ruta, la prueba no avisaria nunca); ahora falla. Y comprueba ademas que el mapa y la imagen parten del mismo
  color (el bloque `CRAMION_HDR_GAIN` empieza con el tono del SDR y el tono de la composicion va justo despues de
  su `#endif`: un paso nuevo puesto entre los dos solo lo veria la imagen), la condicion del daltonismo del mapa y
  el pico de `hdr_output.frag` (el de `hdrPeakRatio`).

### Comprobado (sin cambios)

- Con todo apagado: `composite.frag` sin el define hace la misma aritmetica (el tono solo pasa a una funcion);
  `recordHdrGain` / `recordHdrSceneSnapshot` salen al principio; la LUT identidad se enlaza como antes; el
  Player no cambia nada (`latencyTriggerFlash` sale sin `latency_flash`, `frameRateCapByDriver` es false sin
  Reflex / Anti-Lag 2); `latency_flash` al final del struct y del ini (los ini viejos cargan igual, apagado); la
  linea `[Rendimiento]` solo crece al final y solo con Reflex. Sin cambios de serializacion de escenas, prefabs,
  `.crdata` ni mundos (`color_lut` ya existia: solo cambia el widget del Inspector).
- Vulkan: las barreras de la copia (de textura a origen de copia y vuelta, con las etapas de los pases de
  despues), del mapa de ganancia (de `kRead` a destino y vuelta) y de la salida HDR; el set de la composicion
  usado por el pipeline del mapa (mismos 8 bindings y tipos que `composite_pass_`: layout compatible); push
  constants de 32 y 16 B (< 128); los sets de la salida solo se usan con los 5 bindings escritos
  (`hdr_output_written_`); el binding 7 de cada hueco solo cambia tras esperar a su fence (`bindColorLutSlot`) y
  una LUT enlazada en algun hueco no se suelta. `notifyTransferQueueOutOfBand` solo con una familia de
  transferencia dedicada (nunca la de graficos) y con el mutex de esa cola.
- Reflex: marcas en orden (SIM_START e INPUT_SAMPLE tras la espera, SIM_END y RENDERSUBMIT_START antes del render,
  RENDERSUBMIT_END tras el envio, PRESENT_START/END alrededor de la presentacion), `presentID` del frame en curso
  (`present_id_ + 1` hasta presentar), `VkLatencySubmissionPresentIdNV` en el envio, tope de FPS re-aplicado al
  cambiar (y el bucle espera ese primer frame), Anti-Lag 2 con `maxFPS` en las dos marcas y apagado explicito.
- MEJORA.md: push constants, orden y nombres de los pases y de `[Rendimiento]` respetados (el mapa va dentro de la
  marca "Composicion"; no hay marcas nuevas). En el modo compatible, `composite.frag` solo cambia de forma (el
  tono en una funcion, la misma aritmetica) y `hdr_output.frag` no se usa (sin HDR); el mapa solo se compila
  para Vulkan 1.3.
- (06/12) Los arreglos del 04/12, uno a uno: `accumulateReflexReport` (la lista ordenada, los ya medidos fuera, el
  ultimo medido solo avanza con frames medidos: en una cola los frames acaban en orden, asi que uno en vuelo
  nunca queda detras de uno medido); `outputStatus` (la media se reinicia al cambiar de metodo en
  `prepareSwapchainOutput`); la lista de `drawn_over` cubre todos los pases entre la copia y el FXAA (el picking
  escribe en su propia imagen y las copias a las vistas, Render Textures y VR solo leen); la salida temprana de
  `releaseColorLuts` da lo mismo que `lutCacheVictim`; los cambios del manual (`acceptDroppedFile` solo acepta
  imagenes, scripts, audio, video y assets de la base de datos, y un `.cube` no es ninguno).
- (06/12) `findTransferFamily` nunca devuelve la familia de graficos ni la de presentacion (avisar fuera de banda
  la de graficos sacaria de la medida el frame entero). La variante del mapa no lee `ldr_color_` (solo las
  entradas de la composicion) y no usa el grano, el ruido ni `film.zw`: es igual a la resolucion de salida aunque
  la composicion vaya a la interna (cadena corta de FSR 1). Con el HDR apagado en marcha, los sets de la salida
  apuntan a imagenes destruidas pero no se enlazan (`hdrOutputReady` es false) y se reescriben antes de volver a
  usarse. Un render a textura, un ojo de VR o una vista secundaria no graban el mapa (`presenting_`, sus
  destinos) y no tocan los indicadores del frame principal (`recordHdrPostProcess` los deja a false).
- (06/12) Cache de LUT: una textura solo se suelta si ningun hueco la tiene enlazada, y un hueco solo cambia su
  binding 7 al grabar la composicion tras esperar a su fence: ninguna textura soltada esta en un command buffer
  en vuelo. Un `.cube` que no esta en disco (borrado, ruta mal escrita): `fileTime` da 0 y no se reintenta cada
  segundo (si cuando el archivo aparece). En el juego exportado el Player descomprime el `.crpack` a disco al
  arrancar, asi que la LUT se lee y se vigila igual que en el editor. `composite_hdr_gain.frag.spv` esta en
  `CramionFX_shaders` y `cramionfx_deploy` copia la carpeta entera (llega al editor, al Player y a los juegos
  exportados).
- (06/12) Sin GPU no se puede probar la presentacion, pero las cuentas que si se pueden estan en las pruebas: la
  ganancia con los tres tonos de prueba, por canal, saturacion, viveza, daltonismo, entradas raras y la mascara;
  y los shaders quedan atados a esas cuentas por `testShaderSync`.

### Riesgos que quedan (no se arreglan, y por que)

- **Memoria del HDR en el editor**: con salida HDR, el mapa y la copia (4K: ~99 MB) se crean aunque el editor no
  los use (vistas de ImGui). Los sets de la salida necesitan imagenes validas en los 5 bindings; crearlas solo al
  hacer falta pide imagenes de relleno y reescribir los sets al cambiar: solo editor + HDR, se deja.
- **Hueco 2 (sondas) y la cache de LUT**: el hueco de las sondas no graba la composicion, asi que su binding 7 se
  queda con la LUT que hubiera en la ultima reescritura de todos los huecos (`writeColorLutDescriptors`: al crear
  o redimensionar los destinos) y esa LUT queda fijada: como mucho una LUT de mas en memoria (33^3 en RGBA16F:
  ~0,3 MB). (06/12) Si es una que se edito en disco (vieja), ademas `releaseColorLuts` vuelve a mirar la cache en
  cada frame (un vector de unas 5 entradas) hasta esa reescritura. Soltarla antes pediria dar por hecho que el
  hueco de las sondas nunca enlaza la composicion; no merece el riesgo.
- **Sin `composite_hdr_gain.frag.spv`** (instalacion vieja): se reintenta y se escribe el error en cada
  recreacion de la swapchain (al redimensionar); el HDR sigue, sin luces por encima del papel.
- **Grano y vineta en las luces**: la ganancia multiplica la imagen ya terminada; el grano de una luz sube con
  ella (la misma amplitud relativa que en SDR).
- **La lista de `drawn_over`** (`recordHdrSceneSnapshot`) tiene que seguir a los pases entre la composicion y el
  FXAA: un pase nuevo que no se anada ahi aclararia lo que dibuje en HDR (hay comentario en los dos sitios).
- **(06/12) La copia en `[Rendimiento]`**: va despues de la marca "Composicion", asi que su tiempo (solo con HDR y
  algo dibujado encima) se suma al pase que se marca despues (video, UI en el mundo, contornos o gizmos). No se
  pone una marca nueva para no cambiar la lista de pases (MEJORA.md); a 4K es una copia de 33 MB.
- **(06/12) Filas de la LUT en `componentes-basicos.html`**: escritas a mano (con el enlace a "LUT de color");
  si se regenera la pagina con `cramion_docgen`, salen con el texto de la ayuda del campo.
- Sin GPU: nada de esto se ha visto en pantalla (ver "Probar a mano": 8, 9 y 10 son de la revision).

### Pruebas de la revision

Compilado el 06/12 con `compila.sh` en `build-rm`: `CramionOutputTests`, `CramionFX_shaders`, `CramionCoreTests`,
`CramionApiGraphicsApiTests` y `CramionShaderTests`, sin errores. Los avisos del log son los de `main` (`getenv` y
`sscanf` deprecados, un `-Wswitch` de formatos de textura en `VulkanRenderer.cpp`, funciones sin usar en
`RenderSync.cpp` y `PhysicsSystem.cpp`): ninguno en lo que toca el bloque. El editor y el Player no se volvieron a
compilar (la revision no toca su codigo ni las cabeceras que incluyen, salvo una declaracion nueva en
`DisplayOutput.h`). Pruebas con `bajo.sh`, una a una:

- `CramionOutputTests`: **110 comprobaciones, 0 fallos** (99 antes de la revision). Las 11 nuevas: Reflex (un
  frame aun en la GPU no es una muestra; GPU que acaba antes que la presentacion; la consulta en orden de
  `presentID`, sin los ya medidos ni el que sigue en vuelo; ese frame en la consulta siguiente; solo frames en
  vuelo, nada) y `testShaderSync` (las fuentes estan; la luminancia; entre el tono y la LUT solo lo que repite el
  mapa; el mapa y la imagen parten del mismo color; las formulas del mapa; el pico, el tope y la mascara de
  `hdr_output.frag`).
- Que `testShaderSync` falla de verdad (el shader cambiado a mano y vuelto a dejar igual, comprobado con `cmp`):
  con un paso de mas tras el tope del SDR (`color *= 1.0;`) falla "entre el tono y la LUT..." (110, 1 fallo), y
  con uno entre el `#endif` del bloque y el tono del SDR (`color *= 2.0;`) falla "el mapa y la imagen parten del
  mismo color" (110, 1 fallo).
- `CramionCoreTests`: 102 comprobaciones, 0 fallos.
- `CramionApiGraphicsApiTests`: 69 comprobaciones, 0 fallos.
- `CramionShaderTests`: 19 comprobaciones, 0 fallos.
- Shaders: `CramionFX_shaders` deja `composite_hdr_gain.frag.spv` y las variantes compatibles de `composite.frag` y
  `hdr_output.frag` (la revision no cambia ningun shader).

Sin GPU ni ventana: no se abrio el editor, el Player ni ninguna ventana (ver "Probar a mano", 8 a 10).
