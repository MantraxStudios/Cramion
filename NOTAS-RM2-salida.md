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
  cuando el archivo cambia). Inspector: el campo `LUT (.cube)` del PostProcessing tiene el buscador de archivos y
  acepta soltar el archivo.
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
- `CramionEditor/src/PropertyInspector.cpp`: `color_lut` es una ruta de archivo `.cube` (buscador y soltar).
- `CramionCore/tests/OutputTests.cpp`: pruebas nuevas.
- `docs-src/pages/salida-imagen.html` (nueva, registrada al final de "Graficos" en `docs-src/pages.json`),
  `docs-src/pages/graphics.html` (opciones de salida), `docs-src/pages/componentes-basicos.html` (LUT del
  PostProcessing). No se regenero `docs/manual`.

## CVars y API

- Sin CVars nuevas (siguen `render.output.LowLatency` y `render.output.Hdr`).
- Graphics: `latency_flash` (true/false, por defecto false; se guarda en `Graphics.ini`), `pc_latency_ms` (lectura;
  0 sin Reflex). Sin cambios en el SDK (las opciones de Graphics van por nombre): no hizo falta `cramion_sdkgen`.
- C++: `VulkanRenderer::latencyTriggerFlash()`, `VulkanRenderer::frameRateCapByDriver()`,
  `OutputStatus::breakdown` (`gfx::LatencyBreakdown`), `VulkanDevice::notifyTransferQueueOutOfBand()`,
  `gfx::hdrGain`, `gfx::latencyBackendCapsFps`, `GraphicsSettings::latency_flash`.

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
  composicion mas (la mitad del shader). Solo con HDR y sin vistas del editor.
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
7. Editor con salida HDR: las vistas se ven al brillo de papel (lo esperado) y sin coste extra de GPU.
