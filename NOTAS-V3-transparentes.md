# Notas del bloque TRANSPARENTES (rama v3-transparentes)

ROADMAP 3.1: "Niebla en froxels para transparentes" y "Orden entre familias de
transparentes / OIT". Todo va apagado por defecto: con las tres CVars nuevas en
su valor de fabrica el motor dibuja exactamente lo mismo que antes (mismos
pases, mismo orden, mismos colores). **Nada de lo visual se ha visto en GPU ni
en el editor** (en esta tanda no se puede abrir ninguna ventana): solo compila,
pasan las pruebas de consola y los shaders se validan en sus dos variantes.

## Entrada para el CHANGELOG (estilo de CHANGELOG.md)

### Transparentes: niebla comun, orden entre familias y OIT
- **Niebla en todo lo transparente** (`render.FogOnTransparents`, 0 por defecto = como antes): las particulas, los VFX, los sprites, el vidrio, los `.crshader` con `domain transparent` y el agua leen la misma niebla que lo opaco desde un set comun (`TransparentFog.h`, `transparent_fog_common.glsl`; el ultimo set del layout de cada pasada). `1` = la niebla de altura/distancia de `lighting.frag` (misma formula estable y mismo color: luz media del cielo por sus armonicos, halo hacia el sol y minimo nocturno); `2` = ademas la luz volumetrica hasta cada fragmento. Cada familia la mezcla segun su mezcla: lo que tapa (alfa, vidrio) recibe la luz de la niebla; lo aditivo solo se apaga. Las vistas sin luz del editor (Unlit, Wireframe, depuracion de lightmaps) no llevan niebla.
- **Luz volumetrica en froxels** (modo 2): `volumetric_froxels.comp` integra la MISMA luz que `volumetric.frag` (polvo, volumenes de niebla, sol con sus cascadas, cielo y luces locales) en un volumen de 160 x 90 columnas x 64 rebanadas exponenciales (0,25 a 250 m, RGBA16F, unos 7 MB que solo se reservan la primera vez que se pide). Comparte el codigo con `volumetric.frag` (`volumetric_common.glsl`; el SPIR-V de `volumetric.frag` sale identico) y copia cada frame los descriptores de su set. Solo con la luz volumetrica activa y camara en perspectiva; el **modo compatible** se queda en la niebla analitica (su set no tiene el volumen).
- **Orden entre familias** (`render.TransparentSort`, apagado): el vidrio, los sprites, las particulas y los VFX se dibujan en un solo renderizado y ordenados juntos de atras adelante (`TransparentOrder.h`): las piezas gruesas (cada submalla de vidrio, cada lote de sprites, cada efecto del VFX Graph) se mezclan por distancia sin cambiar su orden interno, y las particulas caen en su hueco entre ellas (busqueda binaria sobre los minimos acumulados, reparto estable). El humo detras de una ventana ya no se pinta encima del cristal. A igual distancia, el orden de siempre. El vidrio con transmision recibe una copia nueva de la escena cuando hay algo dibujado entre dos tandas de vidrio (hasta 4 por vista). El agua y los liquidos van antes que todo (ahora el vidrio va detras del agua).
- **OIT opcional** (`render.Oit`, apagado; nunca en el modo compatible): weighted blended OIT (McGuire y Bavoil 2013) para las particulas de mezcla alfa y los VFX de mezcla alfa y premultiplicada (`OitPass.h`): se suman sin ordenar en un acumulado RGBA16F (rgb = suma de c a w, a = producto de 1 - a) y un peso R16F, los dos con la misma mezcla (no hace falta `independentBlend`), y `oit_composite.frag` los compone una vez sobre la imagen HDR (tambien su cobertura en la mascara reactiva). Los VFX opacos van antes y lo aditivo despues. Unos 10 bytes por pixel que se liberan al apagarlo. Con el orden comun tambien encendido, el vidrio y los sprites van ordenados y las particulas y los VFX por el OIT, despues.
- Pruebas: `CramionTransparentTests` (nueva: mezcla de piezas, huecos contra fuerza bruta, reparto estable, tandas de dibujo, rebanadas de los froxels, la mezcla del OIT en un pixel) y `CramionShaderTests` (cada transparente declara el set de la niebla donde lo enlaza su pasada, el volumen solo fuera del modo compatible, el OIT solo fuera del modo compatible). Manual: `docs-src/pages/transparentes.html`.

## Archivos tocados

Nuevos:
- `CramionFX/include/CramionFX/vk/TransparentFog.h`, `CramionFX/src/vk/TransparentFog.cpp`: el set comun de la niebla (UBO por frame, irradiancia del cielo, volumen de froxels) y el compute de los froxels.
- `CramionFX/include/CramionFX/vk/TransparentOrder.h`: el orden entre familias (solo cabecera, sin Vulkan: lo prueban las pruebas de consola).
- `CramionFX/include/CramionFX/vk/OitPass.h`, `CramionFX/src/vk/OitPass.cpp`: destinos y composicion del OIT; `oitWeight` (referencia en la CPU del shader).
- `CramionFX/src/vk/VulkanRendererTransparents.cpp`: lo transparente del renderizador (crear/liberar, `applyTransparents` al empezar el frame, datos de la niebla, froxels, `recordSortedTransparents`, `recordOitTransparents`).
- Shaders: `transparent_fog_common.glsl`, `volumetric_common.glsl` (lo de `volumetric.frag`, movido tal cual), `volumetric_froxels.comp`, `oit_common.glsl`, `oit_composite.frag`.
- `CramionCore/src/ecs/RenderSyncTransparents.h/.cpp`: las tres CVars y su paso al renderizador.
- `CramionCore/tests/TransparentTests.cpp` (registrada en `CramionCore/CMakeLists.txt` y `cmake/CramionTests.cmake`).
- `docs-src/pages/transparentes.html` (registrada en `docs-src/pages.json`, grupo Graficos, al final).

Compartidos (cambios pequenos y localizados, lo nuevo al final):
- `VulkanRenderer.h`: dos includes y un bloque al final de la clase (palancas publicas y lo privado de lo transparente).
- `VulkanRenderer.cpp`: crear/destruir la niebla, `updateTransparentFog` tras escribir las luces, `applyTransparents` al empezar el frame, los froxels al final de `recordVolumetricPass`, el set de la niebla en el vidrio, `recordGlassPass` partido en `prepareGlassDraws` + `drawGlassRange` (mismo resultado), y en `recordCommandBuffer` las dos ramas nuevas (orden comun y OIT) que sustituyen a sus pasadas solo si estan encendidas.
- `VulkanRendererVfx.cpp`: `recordVfxPass` partido en `prepareVfxDraws` + dibujo (mismo resultado).
- `ParticlePass`, `SpritePass`, `VfxPass`, `WaterPass`, `SkinnedPass` (layout del vidrio): el set de la niebla como ultimo set; dibujo por tramos (orden comun) y pipelines del OIT.
- Shaders comunes: `particle.frag`, `sprite.frag`, `vfx.frag`, `water.frag`, `transparent_fog.glsl` (vidrio y `.crshader` transparentes), `volumetric.frag` (solo pasa a incluir `volumetric_common.glsl`).
- `IblProbe.cpp`: el buffer de armonicos tambien como uniform (uso y barrera).
- `RenderSync.cpp`: un include y una llamada (`syncTransparentSettings`).
- `CramionCore/tests/ShaderTests.cpp`: dos secciones nuevas al final.

## CVars

| CVar | Tipo | Defecto | Que hace |
|---|---|---|---|
| `render.FogOnTransparents` | int 0..2, guardada | 0 | 0 como antes; 1 niebla de altura/distancia en todo lo transparente; 2 ademas la luz volumetrica en froxels (en el modo compatible, como 1) |
| `render.TransparentSort` | bool, guardada | false | Vidrio, sprites, particulas y VFX ordenados juntos por distancia |
| `render.Oit` | bool, guardada | false | Weighted blended OIT para particulas y VFX de mezcla alfa (no en el modo compatible) |

## API nueva (C++, `cramion::gfx`; sin API de scripts: las CVars se cambian con `CVars::set`)

- `VulkanRenderer::setTransparentFogMode/transparentFogMode`, `setTransparentSort/transparentSort`, `setOitEnabled/oitEnabled`.
- `TransparentFog` (set y volumen), `GpuTransparentFog` (192 B, std140), `GpuFroxelPush` (48 B de push constants), `TransparentFogMode`.
- `TransparentOrder.h`: `TransparentFamily`, `TransparentPiece`, `TransparentRun`, `transparentDrawsBefore`, `mergeTransparentPieces`, `TransparentGaps`, `bucketByGap`, `planTransparentRuns`.
- `OitPass`, `oitWeight`, `kOitMaxColor`, `kOitMaxWeight`.
- `ParticlePass::prepare(..., gaps, eye)` (parametros opcionales), `gapCounts`, `recordGap`, `createOitPipeline`, `recordOit`, `recordAdditive`, `hasAlpha`, `setFog`.
- `SpritePass::recordBatches`, `batchDistances`, `setFog`; `VfxPass::recordDrawRange`, `drawDistances`, `OitSubset`, `ensureOitPipelines`, `hasSubset`, `recordDrawSubset`, `setFog`; `WaterPass::setFog`.
- Nombres de pase nuevos (solo con su CVar encendida): `Transparentes (orden comun)` y `Transparentes (OIT)`, en el orden de grabacion (tras `VFX Graph`). Con los valores de fabrica la lista de pases y su orden no cambian (regla de MEJORA.md).

## Pruebas y resultado

Compilado con `v3-tanda/compila.sh` en `build-rm` (clang++ Release; Windows):
`CramionFX_shaders CramionCore CramionShaderTests CramionTransparentTests`, sin
errores. En los archivos tocados no sale ningun aviso nuevo (los que salen ya
estaban: `getenv`, `VfxPass.cpp:2301`, `VulkanRenderer.cpp:9911`,
`RenderSync.cpp:295`). Tras la ultima barrera de los froxels se recompilo
`CramionCore CramionShaderTests CramionTransparentTests` y se repitieron las dos.

Ejecutadas con `v3-tanda/bajo.sh` (una a una, en silencio, sin GPU ni ventana):

- `CramionTransparentTests`: **30 comprobaciones, 0 fallos**. Mezcla de las
  piezas gruesas (4), huecos de las particulas (7, la busqueda binaria contra
  fuerza bruta en 400 casos al azar), reparto estable por hueco (3), tandas de
  dibujo (5, el humo de detras antes que la ventana; tandas <= 2 x piezas + 1 en
  200 casos), niebla (5: `GpuTransparentFog` de 192 B std140, push de los
  froxels <= 128 B, el modo compatible sin volumen, el borde de cada rebanada en
  el centro de su texel, la primera rebanada acaba poco despues de "cerca") y OIT (6: una capa = mezcla alfa, dos capas en
  cualquier orden dan lo mismo, lo cercano pesa mas, opacidad 0 no cambia nada,
  el peso acotado, 30 capas al maximo no desbordan el half float).
- `CramionShaderTests`: **39 comprobaciones, 0 fallos** (19 de antes + 20
  nuevas): `particle`, `sprite`, `vfx`, `glass` y `water` con el set de la
  niebla donde lo enlaza su pasada y el volumen de froxels, y en el modo
  compatible solo la niebla analitica (10); `volumetric_froxels.comp` con los
  bindings de `volumetric.frag` y el volumen (binding 10), tambien compila en
  el modo compatible; `volumetric.frag` sigue con sus 10 bindings; un
  `.crshader` transparente compila con la niebla comun (set 3); OIT:
  `particle.frag` y `vfx.frag` con la constante y la salida del peso (sin ellas
  en el modo compatible) y `oit_composite.frag` en las dos variantes.
- Por ctest: `ctest -R "^(CramionShaderTests|CramionTransparentTests)$"`
  -> 2/2 pasan (etiqueta `rapidos`).
- Antes de compilar, cada SPIR-V nuevo o tocado se comprobo tambien a mano con
  `glslc` (`--target-env=vulkan1.3 -O` y `--target-env=vulkan1.0 -O
  -DCRAMION_COMPAT=1`): las mismas expectativas que las pruebas.

No se ha ejecutado nada con GPU (ni el editor, ni Play, ni el player, ni la
capa de validacion).

## Pendiente y por que

- **Verlo en GPU y en el editor**: prohibido abrir ventanas en esta tanda. Nada de lo visual esta visto: colores de la niebla en lo transparente, froxels, orden y OIT. Ver "Que probar a mano".
- **Fuego y humo volumetricos, lluvia/nieve y liquidos** no leen la niebla comun ni entran en el orden comun: tienen pasadas propias con su propio aspecto (los liquidos y el agua van antes que el orden comun, el fuego y la lluvia despues, como siempre). Siguiente paso natural: el mismo set en `FirePass`, `PrecipitationPass` y `FluidPass`.
- **El orden es por piezas, no por pixel**: un vidrio enorme alrededor de una particula, dos VFX que se cruzan o un lote de sprites largo pueden seguir en el orden equivocado. Dentro de un efecto del VFX Graph el orden es el de siempre.
- **OIT**: no incluye el vidrio (necesita la copia de la escena) ni los sprites (orden de capas en 2D). Los VFX opacos (no escriben depth) se dibujan antes: uno opaco delante del humo queda detras. Nunca en el modo compatible (sus SPIR-V no llevan la segunda salida).
- **Sondas, capturas y vista alambre** siguen el camino de siempre (`capturing_`/Wireframe no usan ni el orden comun ni el OIT).
- `docs/manual` sin regenerar (lo pide la tanda). CramionEditor y CramionPlayer no se han compilado (no se toca su codigo; si `VulkanRenderer.h`, con cambios solo anadidos).
- **Android** sin compilar en esta tanda (solo `build-rm` de Windows). Los archivos nuevos de CramionFX y los shaders entran por los globs de su `CMakeLists.txt` (sin tocarlo); los shaders compilan en el modo compatible.

## Riesgos

- **Layouts con 4 sets** (vidrio, `.crshader` transparentes y agua): justo el minimo garantizado de `maxBoundDescriptorSets`. Ningun dispositivo baja de 4, pero no queda sitio para un quinto.
- **Salida extra en `particle.frag` y `vfx.frag`** (localizacion 1, el peso del OIT) solo fuera del modo compatible: con el OIT apagado no se escribe (constante de especializacion falsa) y no hay destino; es legal en Vulkan, pero la validacion podria avisar de la salida sin destino.
- **Copia de descriptores**: el compute de los froxels copia los 10 bindings del set de `volumetric.frag` de ese frame; si un dia ese set deja algun binding sin escribir, la copia tambien.
- **Sincronizacion de los froxels**: el compute lee en compute las sombras (cascadas y locales) y los armonicos del cielo, que antes solo leian fragment shaders; lleva su propia barrera antes del dispatch (encadenada a las de las sombras) y otra despues hacia los fragment shaders. Razonada con la especificacion, no pasada por la validacion de sincronizacion (ver "Que probar a mano", punto 7).
- **Coste**: los froxels son una fraccion de la luz volumetrica (14.400 hilos, unos 60-120 tramos por columna); el orden comun anade un reparto en la CPU por particula y hasta 3 copias mas de la escena para el vidrio por vista; el OIT dos destinos a pantalla completa y una pasada de composicion. Encender los froxels o el OIT para la GPU una vez (`waitIdle`) al crear sus recursos.
- **Cambio visible con el orden comun**: el vidrio pasa a dibujarse despues del agua (ventana con un lago detras: ahora bien; vidrio sumergido visto a traves de la superficie: ahora encima del agua, antes bien).
- **El buffer de armonicos del cielo** ahora tambien es uniform (`IblProbe`): uso y barrera ampliados; sin cambio con la niebla apagada (se enlaza igual).
- **Pases nuevos en el perfilador** solo con las CVars encendidas; con el orden comun las marcas "Vidrio", "Sprites 2D", "Particulas" y "VFX Graph" miden casi 0 o no salen (todo se cobra en "Transparentes (orden comun)"; con el OIT, las particulas y los VFX en "Transparentes (OIT)"). El reparto del coste de GPU por efecto del VFX Graph (`VisualEffect.cpp` lee el pase "VFX Graph") da 0 con cualquiera de las dos encendida.

## Que probar a mano (GPU / editor)

1. Escena con niebla del post-procesado alta (0,02) y particulas/VFX/sprites lejos: `render.FogOnTransparents` 0 -> 1 -> 2. Con 1 se funden con el fondo como las paredes; las chispas aditivas se apagan, no se vuelven grises. El vidrio y el agua con 0 deben verse exactamente igual que en 2.8.
2. Con luz volumetrica y un foco atravesando humo: con 2 el cono se ve tambien delante de las particulas. Mirar el coste en Insights (`Volumetrica`) y que nada parpadea al girar la camara (froxels de 160 x 90).
3. Camara ortografica y vista 2D: con 2 se queda en la niebla de 1 (sin rayas). Vistas Sin iluminacion y Alambre: sin niebla.
4. Humo (VFX y particulas) detras de una ventana con transmision: `render.TransparentSort` 0 (humo encima del cristal) -> 1 (a traves). Varias ventanas y humo entre ellas (copias de la escena). Arma en primera persona con vidrio: siempre delante.
5. Juego 2D con sprites en capas y particulas: con el orden comun el orden de capas no debe cambiar (todo a la misma profundidad = orden de siempre).
6. Dos emisores de humo que se cruzan: `render.Oit` 1 quita el parpadeo; chispas aditivas encima; un VFX opaco. Redimensionar la ventana con el OIT encendido (los destinos crecen al frame siguiente).
7. Con la capa de validacion de Vulkan (`EngineInfo::enable_validation`, sincronizacion incluida): sin errores con cada CVar encendida, en la vista de Escena y Juego a la vez, y al apagar el OIT (libera sus destinos).
8. Android / modo compatible (`CRAMION_VK_COMPAT=1` en el PC, o un movil): el modo 2 se comporta como 1, `render.Oit` no hace nada, todo lo transparente se ve como antes con 0.
9. VR: un ojo y el otro con niebla y orden comun (el volumen se integra por vista).
