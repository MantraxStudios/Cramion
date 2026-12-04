# NOTAS rm2-salida — Salida de imagen, segunda tanda (HDR exacto, Reflex completo, LUT)

Rama `rm2-salida` (desde `main` dd0e5ca, 2.8.0 sin publicar). Termina lo pendiente de `NOTAS-RM-salida.md`.
Todo sigue apagado por defecto: sin salida HDR ni baja latencia, ningun pase nuevo se graba y la imagen, la
presentacion y las escenas son las de antes. Lo unico que cambia con todo apagado es la LUT `.cube` (ahora sin
`waitIdle` al cambiar y con recarga al editarla en disco) y el campo `color_lut` del Inspector (con buscador).

## Entrada para el CHANGELOG (estilo del proyecto)

- **Salida HDR exacta por canal y con el tono de la escena**: el mapa de ganancia ya no es una aproximacion por
  luminancia con AgX. Una variante de la composicion (`composite.frag` con `CRAMION_HDR_GAIN`,
  `composite_hdr_gain.frag.spv`) usa los mismos ajustes y el mismo tonemapper que eligio la escena (Neutral, ACES,
  AgX, AgX Punchy o ninguno), con la exposicion, el bloom, los rayos, los destellos y la gradacion en HDR de ese
  frame, y escribe por canal lo que la pantalla HDR da de mas: el tono con el hombro llevado hasta los nits maximos
  (`pico * T(x / pico)`) entre el SDR, solo donde el SDR ya llega a su blanco (por el canal mas alto: no cambia el
  tono del pixel). La salida multiplica por ella la imagen ya gradada (LUT, saturacion, vineta): con la gradacion
  neutra el resultado es el tono HDR, y con LUT se conserva la gradacion. Mapa RGBA16F a la resolucion de la
  imagen final (tambien con la cadena corta de FSR 1).
- **La UI en el mundo, los planos de video, los contornos y los gizmos no se aclaran en HDR**: tras la composicion
  se copia la imagen de la escena; donde la imagen final ya no es esa (se dibujo algo encima), sin ganancia.
- **NVIDIA Reflex completo**: la cola de transferencia (subidas del streaming) se marca fuera de banda
  (`vkQueueNotifyOutOfBandNV`); marcas de simulacion y de envio completas tambien sin `beginLatencyFrame` (editor);
  marca TRIGGER_FLASH con el clic izquierdo en el juego (indicador de latencia de Reflex); el tope de FPS del juego lo
  aplica Reflex (`minimumIntervalUs`) y Anti-Lag 2 (`maxFPS`) antes de leer la entrada; boost como antes.
  **Latencia del PC** con Reflex: de la entrada (o el inicio de la simulacion) a lo ultimo del frame (fin del render
  en la GPU o de la presentacion), y por partes (simulacion, envio, presentacion, driver, cola del sistema, GPU), en
  `[Rendimiento]` (`[PC X ms: ...]`, solo con Reflex) y en `Graphics.get("pc_latency_ms")`.
- **LUT .cube**: cache de 4 LUT subidas (cambiar de volumen no relee el disco ni espera a la GPU: el binding de cada
  hueco de frame se cambia cuando ese hueco ya no esta en vuelo); editar el `.cube` en disco lo recarga (se mira la
  fecha cada segundo; una que fallo se reintenta si el archivo cambia). Inspector: el campo `LUT (.cube)` del
  PostProcessing tiene el buscador de archivos y acepta soltar el archivo.

## Archivos

- `CramionFX/shaders/composite.frag`: `applyTone()` (el mismo `if` de antes en una funcion) y, solo con
  `CRAMION_HDR_GAIN`, push constant y la salida del mapa de ganancia tras el tono. Sin el define el shader hace
  exactamente lo mismo que antes.
- `CramionFX/CMakeLists.txt`: compila `composite.frag` otra vez con `-DCRAMION_HDR_GAIN=1` ->
  `composite_hdr_gain.frag.spv` (solo Vulkan 1.3; el modo compatible no tiene HDR).
- `CramionFX/shaders/hdr_output.frag`: bindings nuevos (escena tras FXAA, UI, mapa de ganancia, `ldr_color_` y la
  copia tras la composicion); sin el buffer de exposicion ni la curva AgX propia.
- `CramionFX/include/CramionFX/vk/GpuTypes.h`: `GpuHdrOutputPush` con otros campos (sigue en 32 bytes) y
  `GpuHdrGainPush` (16 bytes).
- `CramionFX/src/vk/VulkanRendererOutput.cpp`: mapa de ganancia (`recordHdrGain`), copia de la escena
  (`recordHdrSceneSnapshot`), `ensureHdrSceneTargets`; Reflex (fuera de banda, tope de FPS, marcas, latencia del PC);
  Anti-Lag 2 con tope; cache de LUT (`uploadColorLut`, `bindColorLutSlot`, `releaseColorLuts`, recarga).
- `CramionFX/include/CramionFX/vk/VulkanRenderer.h`: miembros de lo anterior, `latencyTriggerFlash()`,
  `OutputStatus::breakdown`.
- `CramionFX/src/vk/VulkanRenderer.cpp` (compartido): 3 lineas — la llamada a `recordHdrGain` tras la composicion,
  la de `recordHdrSceneSnapshot` tras la cadena de composicion y `fillColorLutSettings(settings, frame_index)`.
- `CramionFX/include/CramionFX/vk/DisplayOutput.h`, `src/vk/DisplayOutput.cpp`: logica sin GPU (pico, hombro,
  ganancia por canal, mascara de UI, victima de la cache de LUT, intervalo de Reflex, maxFPS de Anti-Lag,
  `ReflexFrameTimes` -> `LatencyBreakdown`, media movil).
- `CramionFX/include/CramionFX/vk/VulkanDevice.h`, `src/vk/VulkanDevice.cpp`: `notifyTransferQueueOutOfBand()`.
- `CramionEditor/player/PlayerMain.cpp`: `latencyTriggerFlash()` con el clic izquierdo; `[PC ...]` en
  `[Rendimiento]` solo con Reflex (sin Reflex la linea es la de antes).
- `CramionEditor/src/GraphicsConfig.cpp`: lectura `pc_latency_ms`.
- `CramionEditor/src/PropertyInspector.cpp`: `color_lut` es una ruta de archivo `.cube` (buscador y soltar).
- `CramionCore/tests/OutputTests.cpp`: pruebas nuevas.

## CVars y API

- Sin CVars nuevas (siguen `render.output.LowLatency` y `render.output.Hdr`).
- `Graphics.get("pc_latency_ms")` (lectura; 0 sin Reflex). Sin cambios en el SDK (las opciones de Graphics van por
  nombre): no hizo falta `cramion_sdkgen`.
- C++: `VulkanRenderer::latencyTriggerFlash()`, `OutputStatus::breakdown` (`gfx::LatencyBreakdown`),
  `VulkanDevice::notifyTransferQueueOutOfBand()`.

## Pruebas

RESULTADOS_PRUEBAS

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

## Pendiente (y por que)

- **Vista Escena / Juego del editor en HDR**: siguen al brillo de papel (sin luces por encima). Son imagenes RGBA8
  dibujadas por ImGui dentro de la capa de UI, que en HDR va siempre al papel. Hacerlo bien pide: guardar por vista
  (2 huecos) una copia del mapa de ganancia y de la copia de la escena (tambien en los frames que no presentan),
  que el editor diga en que rectangulo de la ventana dibuja cada vista, y en `hdr_output.frag` aplicar la ganancia
  solo donde el pixel de la UI es el de la imagen de la vista (comparando, para no aclarar menus o ventanas encima).
  Son cambios en `EditorApp`, `ImGuiLayer` y el renderizador que no se pueden comprobar sin abrir el editor en una
  pantalla HDR; queda documentado el diseno. El juego exportado (y Play a pantalla completa en el Player) si tiene
  el HDR completo.
- **Marcas fuera de banda por envio** (`OUT_OF_BAND_RENDERSUBMIT_*`, `OUT_OF_BAND_PRESENT_*`): se avisa de la cola
  de transferencia con `vkQueueNotifyOutOfBandNV`, que es lo que pide NVIDIA para colas que no son del frame; las
  marcas por envio necesitarian la swapchain dentro de `VulkanDevice::submitUpload` (otro hilo). No hay otra cola
  de presentacion fuera de banda en el motor.
- **Marcas de Reflex desde otros hilos**: el bucle del juego es de un hilo (simulacion y render en el mismo); no hay
  hilo de simulacion aparte al que poner marcas.
- **PC Latency Ping**: solo existe en la API de D3D (Reflex SDK); en Vulkan no hay marca de ping. La medida de
  latencia del PC va por `vkGetLatencyTimingsNV`.
- **Android / modo compatible**: HDR y baja latencia siguen forzados apagados (sin dispositivos para probar; el
  shader del mapa de ganancia solo se compila para Vulkan 1.3).
- Probar en GPU (no se abrio ninguna ventana).

## Riesgos

- `composite.frag` cambia de forma (el tono en una funcion, mismo calculo): si otro bloque toca esa zona habra
  conflicto al fusionar; el comportamiento sin el define es identico.
- El pipeline del mapa de ganancia usa los sets de la composicion (layout identico, distinto objeto): valido en
  Vulkan; si otro bloque anade un binding a la composicion hay que anadirlo tambien en `composite_bindings` de
  `createOutputTargets` (VulkanRendererOutput.cpp).
- En HDR, una copia RGBA8 de la imagen y un mapa RGBA16F a la resolucion de salida (4K: 33 + 66 MB) y un pase de
  composicion mas (la mitad del shader). Solo con HDR.
- La recarga de una LUT nueva sube la textura con `submitOneTime` (espera a su propio envio, no a toda la GPU): un
  tiron pequeno al cargar una LUT que no estaba en la cache.
- `GpuHdrOutputPush` cambia de campos (mismo tamano); solo lo usa `hdr_output.frag`.

## Probar a mano (GPU / editor)

1. Todo apagado: misma imagen, mismo `[Rendimiento]` y mismo log que en 2.8.0.
2. `render.output.Hdr 1` con Windows en HDR, en el juego exportado: el sol y las luces fuertes brillan por encima del
   blanco de la UI con el color del tonemapper de la escena (probar Neutral, ACES, AgX); los medios tonos iguales que
   en SDR; con una LUT `.cube` la gradacion se conserva en las luces; un cartel de UI en el mundo, un plano de video y
   los contornos de juego delante del sol NO deslumbran; `hdr_max_nits` cambia hasta donde suben las luces.
3. Con FSR 1 (cadena corta) y con DLSS/FSR 3: lo mismo (el mapa se calcula a la resolucion de salida).
4. NVIDIA con `low_latency on/boost`: el log dice "Reflex: cola de transferencia fuera de banda"; `[Rendimiento]`
   lleva `[PC X ms: ...]`; con un tope de FPS (`fpsLimit`) los FPS se quedan en el tope; el indicador de latencia de
   Reflex (GeForce Experience / monitor con Reflex Analyzer) parpadea con el clic.
5. AMD con Anti-Lag 2 y tope de FPS: se queda en el tope.
6. Editor: en el PostProcessing, el boton de buscar del campo LUT lista los `.cube`; editar el `.cube` y guardarlo
   lo recarga en un segundo; dos volumenes con LUT distintas: cruzar el borde no da tirones (sin "LUT de color:" en
   el log al volver a una ya cargada).
